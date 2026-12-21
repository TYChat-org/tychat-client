// PluginManager 测试：清单解析、校验、路径穿越防护。

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QTimer>

#include <cstdio>

#include "core/PluginManager.h"
#include "xpr/Kernel.h"
#include "xpr/Manifest.h"
#include "xpr/ManifestValidator.h"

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

static QString makeRoot(const QString &name)
{
    const QString base = QDir(QCoreApplication::applicationDirPath())
                             .absoluteFilePath(QStringLiteral("../../tmp/plugin-test"));
    const QString root = base + QLatin1Char('/') + name;
    QDir(root).removeRecursively();
    QDir().mkpath(root);
    return root;
}

static void writePlugin(const QString &root, const QString &id, const QJsonObject &manifest,
                        bool createEntry = true)
{
    const QString dir = root + QStringLiteral("/ExPlugin/") + id;
    QDir().mkpath(dir);

    QFile f(dir + QStringLiteral("/plugin.json"));
    f.open(QIODevice::WriteOnly);
    f.write(QJsonDocument(manifest).toJson());
    f.close();

    if (createEntry) {
        QString entry = manifest.value(QStringLiteral("entry")).toString();
        if (entry.isEmpty()) {
            entry = manifest.value(QStringLiteral("runtime"))
                        .toObject()
                        .value(QStringLiteral("entry"))
                        .toString();
        }
        if (!entry.isEmpty()) {
            QFile e(dir + QLatin1Char('/') + entry);
            e.open(QIODevice::WriteOnly);
            e.write("x");
            e.close();
        }
    }
}

static QJsonObject baseManifest(const QString &id, const QString &type = QStringLiteral("server"))
{
    QJsonObject o;
    o.insert(QStringLiteral("id"), id);
    o.insert(QStringLiteral("name"), QStringLiteral("测试插件"));
    o.insert(QStringLiteral("version"), QStringLiteral("0.1.0"));
    o.insert(QStringLiteral("type"), type);
    o.insert(QStringLiteral("entry"), QStringLiteral("run.exe"));
    return o;
}

// ---------------------------------------------------------------------------

static void testEmptyDir()
{
    const QString root = makeRoot(QStringLiteral("empty"));
    PluginManager pm;
    CHECK_EQ(pm.scan(root), 0);
    CHECK_EQ(pm.count(), 0);
}

static void testValidPlugin()
{
    const QString root = makeRoot(QStringLiteral("valid"));
    writePlugin(root, QStringLiteral("hub"), baseManifest(QStringLiteral("hub")));

    PluginManager pm;
    CHECK_EQ(pm.scan(root), 1);
    CHECK(pm.hasType(QStringLiteral("server")));
    CHECK(!pm.hasType(QStringLiteral("tool")));

    const PluginInfo info = pm.findFirst(QStringLiteral("server"));
    CHECK(info.valid);
    CHECK_EQ(info.id, QStringLiteral("hub"));
    CHECK_EQ(info.type, QStringLiteral("server"));
    CHECK_EQ(info.entry, QStringLiteral("run.exe"));
}

static void testMissingFields()
{
    const QString root = makeRoot(QStringLiteral("missing"));

    // 缺 type
    QJsonObject a = baseManifest(QStringLiteral("a"));
    a.remove(QStringLiteral("type"));
    writePlugin(root, QStringLiteral("a"), a);

    // 缺 entry
    QJsonObject b = baseManifest(QStringLiteral("b"));
    b.remove(QStringLiteral("entry"));
    writePlugin(root, QStringLiteral("b"), b);

    // 缺 name
    QJsonObject c = baseManifest(QStringLiteral("c"));
    c.remove(QStringLiteral("name"));
    writePlugin(root, QStringLiteral("c"), c);

    PluginManager pm;
    CHECK_EQ(pm.scan(root), 0);
}

static void testEntryMissing()
{
    const QString root = makeRoot(QStringLiteral("noentry"));
    writePlugin(root, QStringLiteral("hub"), baseManifest(QStringLiteral("hub")), false);

    PluginManager pm;
    CHECK_EQ(pm.scan(root), 0);
}

static void testPathTraversal()
{
    const QString root = makeRoot(QStringLiteral("traversal"));
    QJsonObject m = baseManifest(QStringLiteral("evil"));
    m.insert(QStringLiteral("entry"), QStringLiteral("../../../evil.exe"));
    writePlugin(root, QStringLiteral("evil"), m, false);

    PluginManager pm;
    CHECK_EQ(pm.scan(root), 0);
}

static void testBadJson()
{
    const QString root = makeRoot(QStringLiteral("badjson"));
    const QString dir = root + QStringLiteral("/ExPlugin/broken");
    QDir().mkpath(dir);
    QFile f(dir + QStringLiteral("/plugin.json"));
    f.open(QIODevice::WriteOnly);
    f.write("{not valid json");
    f.close();

    PluginManager pm;
    CHECK_EQ(pm.scan(root), 0);
}

static void testMultiplePlugins()
{
    const QString root = makeRoot(QStringLiteral("multi"));
    writePlugin(root, QStringLiteral("hub"), baseManifest(QStringLiteral("hub"), QStringLiteral("server")));
    writePlugin(root, QStringLiteral("toolbox"), baseManifest(QStringLiteral("toolbox"), QStringLiteral("tool")));

    PluginManager pm;
    CHECK_EQ(pm.scan(root), 2);
    CHECK(pm.hasType(QStringLiteral("server")));
    CHECK(pm.hasType(QStringLiteral("tool")));
    CHECK_EQ(pm.findFirst(QStringLiteral("tool")).id, QStringLiteral("toolbox"));
}

static void testNoExPluginDir()
{
    const QString root = makeRoot(QStringLiteral("nodir"));
    PluginManager pm;
    CHECK_EQ(pm.scan(root), 0);
    CHECK(!PluginManager::pluginDirExists(root));
}

static void testUiInjection()
{
    const QString root = makeRoot(QStringLiteral("ui"));

    QJsonObject m = baseManifest(QStringLiteral("hub"));

    QJsonArray menu;
    {
        QJsonObject i1;
        i1.insert(QStringLiteral("label"), QStringLiteral("启动服务端"));
        i1.insert(QStringLiteral("action"), QStringLiteral("launch"));
        menu.append(i1);

        QJsonObject i2;
        i2.insert(QStringLiteral("label"), QStringLiteral("打开数据目录"));
        i2.insert(QStringLiteral("action"), QStringLiteral("open"));
        i2.insert(QStringLiteral("target"), QStringLiteral("%APPDATA%\\TYChat"));
        menu.append(i2);
    }

    QJsonObject panel;
    panel.insert(QStringLiteral("title"), QStringLiteral("服务端"));
    panel.insert(QStringLiteral("file"), QStringLiteral("panel.html"));

    QJsonObject ui;
    ui.insert(QStringLiteral("menu"), menu);
    ui.insert(QStringLiteral("panel"), panel);
    m.insert(QStringLiteral("ui"), ui);

    writePlugin(root, QStringLiteral("hub"), m);

    // 创建 panel.html
    QFile pf(root + QStringLiteral("/ExPlugin/hub/panel.html"));
    pf.open(QIODevice::WriteOnly);
    pf.write("<html><body>panel</body></html>");
    pf.close();

    PluginManager pm;
    CHECK_EQ(pm.scan(root), 1);

    const PluginInfo info = pm.findFirst(QStringLiteral("server"));
    CHECK_EQ(info.menuItems.size(), 2);
    CHECK_EQ(info.menuItems[0].label, QStringLiteral("启动服务端"));
    CHECK_EQ(info.menuItems[0].action, QStringLiteral("launch"));
    CHECK_EQ(info.menuItems[1].action, QStringLiteral("open"));
    CHECK(info.menuItems[1].target.contains(QStringLiteral("TYChat")));

    CHECK(info.panel.valid);
    CHECK_EQ(info.panel.title, QStringLiteral("服务端"));
    CHECK_EQ(info.panel.file, QStringLiteral("panel.html"));
}

static void testPanelMissing()
{
    const QString root = makeRoot(QStringLiteral("nopanel"));

    QJsonObject m = baseManifest(QStringLiteral("hub"));
    QJsonObject panel;
    panel.insert(QStringLiteral("file"), QStringLiteral("nothere.html"));
    QJsonObject ui;
    ui.insert(QStringLiteral("panel"), panel);
    m.insert(QStringLiteral("ui"), ui);

    writePlugin(root, QStringLiteral("hub"), m);

    PluginManager pm;
    CHECK_EQ(pm.scan(root), 1);
    // 面板文件不存在 → 面板无效，但插件本身仍可用
    CHECK(!pm.findFirst(QStringLiteral("server")).panel.valid);
}

static void testExpandPath()
{
    const QString expanded = PluginManager::expandPath(QStringLiteral("%APPDATA%\\TYChat"));
    CHECK(!expanded.contains(QStringLiteral("%APPDATA%")));
    CHECK(expanded.contains(QStringLiteral("TYChat")));
}

// ---------------------------------------------------------------------------
// XPR 内核：契约版本、兼容映射、拒绝原因
// ---------------------------------------------------------------------------

static QJsonObject baseV2Manifest(const QString &id)
{
    QJsonObject runtime;
    runtime.insert(QStringLiteral("type"), QStringLiteral("process"));
    runtime.insert(QStringLiteral("entry"), QStringLiteral("run.exe"));
    runtime.insert(QStringLiteral("args"), QJsonArray{ QStringLiteral("--host-bridge") });
    runtime.insert(QStringLiteral("readyTimeoutMs"), 3000);

    QJsonObject requiresObj;
    requiresObj.insert(QStringLiteral("hostApi"), 1);

    QJsonArray caps;
    caps.append(QStringLiteral("service.demo"));

    QJsonObject menu;
    menu.insert(QStringLiteral("id"), QStringLiteral("demo.start"));
    menu.insert(QStringLiteral("slot"), QStringLiteral("MenuServices"));
    menu.insert(QStringLiteral("label"), QStringLiteral("启动演示"));
    menu.insert(QStringLiteral("action"), QStringLiteral("plugin.start"));
    QJsonArray menus;
    menus.append(menu);

    QJsonObject contributes;
    contributes.insert(QStringLiteral("capabilities"), caps);
    contributes.insert(QStringLiteral("menus"), menus);

    QJsonArray subs;
    subs.append(QStringLiteral("ChatMessageInbound"));

    QJsonObject o;
    o.insert(QStringLiteral("apiVersion"), 1);
    o.insert(QStringLiteral("id"), id);
    o.insert(QStringLiteral("name"), QStringLiteral("演示插件"));
    o.insert(QStringLiteral("version"), QStringLiteral("1.0.0"));
    o.insert(QStringLiteral("runtime"), runtime);
    o.insert(QStringLiteral("requires"), requiresObj);
    o.insert(QStringLiteral("contributes"), contributes);
    o.insert(QStringLiteral("subscriptions"), subs);
    return o;
}

static void testApiVersionDefaultsToOne()
{
    const QString root = makeRoot(QStringLiteral("apiversion-default"));
    // 旧清单：完全没有 apiVersion 字段 → 按 1 处理并标记 legacy
    writePlugin(root, QStringLiteral("hub"), baseManifest(QStringLiteral("hub")));

    xpr::Kernel k;
    CHECK_EQ(k.scan(root), 1);

    const xpr::Manifest m = k.findById(QStringLiteral("hub"));
    CHECK(m.valid);
    CHECK(m.legacy);
    CHECK_EQ(m.apiVersion, 1);
    CHECK_EQ(m.hostApi, 1);
}

static void testApiVersionTooNew()
{
    const QString root = makeRoot(QStringLiteral("apiversion-new"));
    QJsonObject m = baseV2Manifest(QStringLiteral("future"));
    m.insert(QStringLiteral("apiVersion"), xpr::kApiVersion + 1);
    writePlugin(root, QStringLiteral("future"), m);

    xpr::Kernel k;
    CHECK_EQ(k.scan(root), 0);
    CHECK_EQ(k.rejections().size(), 1);
    CHECK(!k.rejections().isEmpty());
    if (!k.rejections().isEmpty()) {
        CHECK(k.rejections().first().reason.contains(QStringLiteral("apiVersion")));
    }
}

static void testLegacyTypeMapping()
{
    const QString root = makeRoot(QStringLiteral("legacy-map"));
    writePlugin(root, QStringLiteral("hub"), baseManifest(QStringLiteral("hub"), QStringLiteral("server")));
    writePlugin(root, QStringLiteral("toolbox"), baseManifest(QStringLiteral("toolbox"), QStringLiteral("tool")));

    xpr::Kernel k;
    CHECK_EQ(k.scan(root), 2);

    const xpr::Manifest server = k.findById(QStringLiteral("hub"));
    CHECK(server.capabilities.contains(QStringLiteral("ServiceServer")));
    CHECK_EQ(server.legacyType, QStringLiteral("server"));

    const xpr::Manifest tool = k.findById(QStringLiteral("toolbox"));
    CHECK(tool.capabilities.contains(QStringLiteral("tool")));
    CHECK_EQ(tool.legacyType, QStringLiteral("tool"));
    CHECK(k.hasCapability(QStringLiteral("tool")));
}

static void testDuplicateId()
{
    const QString root = makeRoot(QStringLiteral("dupid"));
    writePlugin(root, QStringLiteral("one"), baseManifest(QStringLiteral("same")));
    writePlugin(root, QStringLiteral("two"), baseManifest(QStringLiteral("same")));

    xpr::Kernel k;
    CHECK_EQ(k.scan(root), 1);
    CHECK_EQ(k.rejections().size(), 1);
}

static void testV2Manifest()
{
    const QString root = makeRoot(QStringLiteral("v2"));
    writePlugin(root, QStringLiteral("demo"), baseV2Manifest(QStringLiteral("demo")));

    xpr::Kernel k;
    CHECK_EQ(k.scan(root), 1);

    const xpr::Manifest m = k.findById(QStringLiteral("demo"));
    CHECK(m.valid);
    CHECK(!m.legacy);
    CHECK_EQ(m.apiVersion, 1);
    CHECK(m.isProcess());
    CHECK_EQ(m.entry, QStringLiteral("run.exe"));
    CHECK_EQ(m.args.size(), 1);
    CHECK_EQ(m.readyTimeoutMs, 3000);
    CHECK_EQ(m.subscriptions.size(), 1);
    CHECK(m.capabilities.contains(QStringLiteral("service.demo")));
    CHECK(!m.manifestHash.isEmpty()); // M1 增量对账依赖的清单指纹
    CHECK_EQ(m.menus.size(), 1);
    CHECK_EQ(m.menus.first().slot, QStringLiteral("MenuServices"));
    CHECK_EQ(m.menus.first().action, QStringLiteral("plugin.start"));
}

static void testBuiltinRendererMapping()
{
    const QString root = makeRoot(QStringLiteral("builtin-map"));

    QJsonObject m = baseManifest(QStringLiteral("mgr"), QStringLiteral("builtin"));
    m.insert(QStringLiteral("entry"), QString());

    QJsonObject panel;
    panel.insert(QStringLiteral("title"), QStringLiteral("插件"));
    panel.insert(QStringLiteral("type"), QStringLiteral("plugin-manager"));
    QJsonObject ui;
    ui.insert(QStringLiteral("panel"), panel);
    m.insert(QStringLiteral("ui"), ui);

    writePlugin(root, QStringLiteral("mgr"), m, false);

    xpr::Kernel k;
    CHECK_EQ(k.scan(root), 1);

    const xpr::Manifest km = k.findById(QStringLiteral("mgr"));
    CHECK(km.runtimeType == xpr::RuntimeType::InProcess);
    CHECK_EQ(km.panels.size(), 1);
    CHECK_EQ(km.panels.first().renderer, QStringLiteral("builtin.manager"));
    CHECK(km.panels.first().valid);

    // 门面投影：M3 起直接暴露渲染器名，由 PanelRendererRegistry 查表
    PluginManager pm;
    CHECK_EQ(pm.scan(root), 1);
    const PluginInfo info = pm.findFirst(QStringLiteral("builtin"));
    CHECK(info.builtin);
    CHECK_EQ(info.panel.type, QStringLiteral("builtin.manager"));
    CHECK_EQ(info.panel.title, QStringLiteral("插件"));
}

static void testPanelTraversalRejected()
{
    const QString root = makeRoot(QStringLiteral("panel-traversal"));

    // 在插件目录之外放一个 html，验证面板路径不能越界
    QDir().mkpath(root + QStringLiteral("/outside"));
    QFile out(root + QStringLiteral("/outside/evil.html"));
    out.open(QIODevice::WriteOnly);
    out.write("<html>evil</html>");
    out.close();

    QJsonObject m = baseManifest(QStringLiteral("hub"));
    QJsonObject panel;
    panel.insert(QStringLiteral("title"), QStringLiteral("越界"));
    panel.insert(QStringLiteral("file"), QStringLiteral("../../outside/evil.html"));
    QJsonObject ui;
    ui.insert(QStringLiteral("panel"), panel);
    m.insert(QStringLiteral("ui"), ui);
    writePlugin(root, QStringLiteral("hub"), m);

    xpr::Kernel k;
    CHECK_EQ(k.scan(root), 1);

    const xpr::Manifest km = k.findById(QStringLiteral("hub"));
    CHECK_EQ(km.panels.size(), 1);
    CHECK(!km.panels.first().valid); // 面板被拒，但插件本身仍可用
    CHECK(km.panels.first().absPath.isEmpty());
}

static void testSiblingPrefixTraversal()
{
    const QString root = makeRoot(QStringLiteral("prefix-traversal"));

    // 与 hub 同级的 hub2 目录里放一个 exe：
    // 按裸前缀比较会把 ExPlugin/hub2/x.exe 误判成「在 ExPlugin/hub 内」
    QDir().mkpath(root + QStringLiteral("/ExPlugin/hub2"));
    QFile evil(root + QStringLiteral("/ExPlugin/hub2/x.exe"));
    evil.open(QIODevice::WriteOnly);
    evil.write("x");
    evil.close();

    QJsonObject m = baseManifest(QStringLiteral("hub"));
    m.insert(QStringLiteral("entry"), QStringLiteral("../hub2/x.exe"));
    writePlugin(root, QStringLiteral("hub"), m, false);

    xpr::Kernel k;
    CHECK_EQ(k.scan(root), 0);
    CHECK_EQ(k.rejections().size(), 1);
}

static void testStdioDefaultsToInherit()
{
    const QString root = makeRoot(QStringLiteral("stdio"));
    // 旧清单：没有 runtime → 默认继承 stdio，保持 startDetached 语义
    writePlugin(root, QStringLiteral("inherited"), baseManifest(QStringLiteral("inherited")));

    // 显式声明 rpc 桥接
    QJsonObject runtime;
    runtime.insert(QStringLiteral("type"), QStringLiteral("process"));
    runtime.insert(QStringLiteral("entry"), QStringLiteral("run.exe"));
    runtime.insert(QStringLiteral("stdio"), QStringLiteral("rpc"));

    QJsonObject bridged = baseV2Manifest(QStringLiteral("bridged"));
    bridged.insert(QStringLiteral("runtime"), runtime);
    writePlugin(root, QStringLiteral("bridged"), bridged);

    xpr::Kernel k;
    CHECK_EQ(k.scan(root), 2);
    CHECK(k.findById(QStringLiteral("inherited")).stdio == xpr::StdioMode::Inherit);
    CHECK(k.findById(QStringLiteral("bridged")).stdio == xpr::StdioMode::Rpc);
}

static void testScanIsReconcile()
{
    const QString root = makeRoot(QStringLiteral("reconcile"));
    writePlugin(root, QStringLiteral("hub"), baseManifest(QStringLiteral("hub")));

    xpr::Kernel k;
    CHECK_EQ(k.scan(root), 1);

    const QString hash1 = k.findById(QStringLiteral("hub")).manifestHash;
    const xpr::PluginState state1 = k.findById(QStringLiteral("hub")).state;
    CHECK(!hash1.isEmpty());

    // 清单没变：刷新不能击落实例状态
    CHECK_EQ(k.scan(root), 1);
    CHECK_EQ(k.findById(QStringLiteral("hub")).manifestHash, hash1);
    CHECK(k.findById(QStringLiteral("hub")).state == state1);

    // 清单被改：标记 NeedsRestart
    QJsonObject changed = baseManifest(QStringLiteral("hub"));
    changed.insert(QStringLiteral("description"), QStringLiteral("改过的说明"));
    writePlugin(root, QStringLiteral("hub"), changed);

    CHECK_EQ(k.scan(root), 1);
    CHECK(k.findById(QStringLiteral("hub")).state == xpr::PluginState::NeedsRestart);
}

static void testRemovedPlugin()
{
    const QString root = makeRoot(QStringLiteral("removed"));
    writePlugin(root, QStringLiteral("hub"), baseManifest(QStringLiteral("hub")));
    writePlugin(root, QStringLiteral("toolbox"), baseManifest(QStringLiteral("toolbox"), QStringLiteral("tool")));

    xpr::Kernel k;
    CHECK_EQ(k.scan(root), 2);

    QDir(root + QStringLiteral("/ExPlugin/toolbox")).removeRecursively();

    CHECK_EQ(k.scan(root), 1);
    CHECK(k.removedIds().contains(QStringLiteral("toolbox")));
    CHECK(!k.findById(QStringLiteral("toolbox")).valid);
}

static void testDependencyCycle()
{
    const QString root = makeRoot(QStringLiteral("cycle"));

    QJsonObject requiresA;
    requiresA.insert(QStringLiteral("plugins"), QJsonArray{ QStringLiteral("b") });
    QJsonObject a = baseManifest(QStringLiteral("a"));
    a.insert(QStringLiteral("requires"), requiresA);

    QJsonObject requiresB;
    requiresB.insert(QStringLiteral("plugins"), QJsonArray{ QStringLiteral("a") });
    QJsonObject b = baseManifest(QStringLiteral("b"));
    b.insert(QStringLiteral("requires"), requiresB);

    writePlugin(root, QStringLiteral("a"), a);
    writePlugin(root, QStringLiteral("b"), b);

    xpr::Kernel k;
    CHECK_EQ(k.scan(root), 0);
    CHECK_EQ(k.rejections().size(), 2);
    CHECK(!k.rejections().isEmpty());
    if (!k.rejections().isEmpty()) {
        CHECK(k.rejections().first().reason.contains(QStringLiteral("循环依赖")));
    }
}

static void testExpandPathVariables()
{
    // 变量表来自 shared/plugin-api.h：%PROGRAMDATA% / %USERPROFILE% 必须能展开
    const QString expanded = xpr::Kernel::expandPath(
        QStringLiteral("%PROGRAMDATA%/%USERPROFILE%"));
    CHECK(!expanded.contains(QLatin1Char('%')));
}

static void testRealPluginSamples()
{
    // build/client/bin → 仓库根
    const QString root = QDir(QCoreApplication::applicationDirPath())
                             .absoluteFilePath(QStringLiteral("../../.."));
    // 打包产物目录：默认 <仓根>/dist；伞仓（或 CI）可用 TYCHAT_DIST_DIR 指向打包目录
    QString distRoot = qEnvironmentVariable("TYCHAT_DIST_DIR");
    if (distRoot.isEmpty()) distRoot = root + QStringLiteral("/dist");

    // 样本一：客户端便携目录里的内置插件（builtin + plugin-manager 面板）
    const QString appDir = distRoot + QStringLiteral("/TYChat");
    if (QDir(xpr::Kernel::pluginDirOf(appDir)).exists()) {
        xpr::Kernel k;
        CHECK(k.scan(appDir) >= 1);

        const xpr::Manifest mgr = k.findById(QStringLiteral("ExPluginManager"));
        CHECK(mgr.valid);
        if (mgr.valid) {
            CHECK(!mgr.isProcess());
            // 样本清单已带 apiVersion: 1 → 不再是 legacy（旧断言已过时）
            CHECK(!mgr.legacy);
            CHECK_EQ(mgr.legacyType, QStringLiteral("builtin"));
            CHECK_EQ(mgr.panels.size(), 1);
            if (!mgr.panels.isEmpty()) {
                CHECK_EQ(mgr.panels.first().renderer, QStringLiteral("builtin.manager"));
                CHECK(mgr.panels.first().valid);
            }
        }
    } else {
        std::printf("[plugin] 跳过 dist 客户端样本（目录不存在）\n");
    }

    // 样本二：Hub 插件目录（server + 两条菜单 + html 面板）
    const QString hubDir = distRoot + QStringLiteral("/TYChat-Hub-Plugin");
    if (QFileInfo::exists(hubDir + QStringLiteral("/plugin.json"))) {
        QString err;
        const xpr::Manifest hub = xpr::validatePluginDir(hubDir, &err);
        CHECK(hub.valid);
        if (hub.valid) {
            CHECK(hub.isProcess());
            CHECK(!hub.legacy);
            CHECK_EQ(hub.legacyType, QStringLiteral("server"));
            // Hub 插件已声明 stdio: rpc（接入 XPR 插件协议）
            CHECK(hub.stdio == xpr::StdioMode::Rpc);
            CHECK(hub.capabilities.contains(QStringLiteral("ServiceServer")));
            // 菜单项数量随插件功能演进，只断言「至少包含启动入口」，不写死条数
            CHECK(hub.menus.size() >= 2);
            CHECK_EQ(hub.panels.size(), 1);
            if (!hub.panels.isEmpty()) {
                CHECK_EQ(hub.panels.first().renderer, QStringLiteral("html"));
                CHECK(hub.panels.first().valid);
            }
        }
    } else {
        std::printf("[plugin] 跳过 Hub 插件样本（目录不存在）\n");
    }
}

// ---------------------------------------------------------------------------
// 异步扫描：结果一致性、批次作废、耗时对比
// ---------------------------------------------------------------------------

static void testAsyncScanMatchesSync()
{
    const QString root = makeRoot(QStringLiteral("async-scan"));
    for (int i = 0; i < 12; ++i) {
        const QString id = QStringLiteral("p%1").arg(i);
        writePlugin(root, id, baseManifest(id));
    }

    xpr::Kernel k;
    int finished = -1;
    bool started = false;
    QObject::connect(&k, &xpr::Kernel::scanStarted, [&] { started = true; });
    QObject::connect(&k, &xpr::Kernel::scanFinished, [&](int n) { finished = n; });

    k.scanAsync(root);
    CHECK(started);
    CHECK(k.isScanning()); // 立即返回，工作交给线程池

    QEventLoop loop;
    QObject::connect(&k, &xpr::Kernel::scanFinished, &loop, [&] { loop.quit(); });
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    loop.exec();

    CHECK_EQ(finished, 12);
    CHECK(!k.isScanning());
    CHECK_EQ(k.count(), 12);

    // 与同步扫描结果完全一致
    xpr::Kernel sync;
    CHECK_EQ(sync.scan(root), 12);
    CHECK_EQ(k.count(), sync.count());
    CHECK(k.findById(QStringLiteral("p7")).valid);
    CHECK(sync.findById(QStringLiteral("p7")).valid);
}

static void testAsyncScanNewBatchWins()
{
    const QString root = makeRoot(QStringLiteral("async-batch"));
    for (int i = 0; i < 8; ++i) {
        const QString id = QStringLiteral("q%1").arg(i);
        writePlugin(root, id, baseManifest(id));
    }

    xpr::Kernel k;
    int finishedTimes = 0;
    QObject::connect(&k, &xpr::Kernel::scanFinished, [&](int) { ++finishedTimes; });

    k.scanAsync(root);
    k.scanAsync(root); // 上一次批次作废

    QEventLoop loop;
    QObject::connect(&k, &xpr::Kernel::scanFinished, &loop, [&] { loop.quit(); });
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    loop.exec();

    CHECK_EQ(finishedTimes, 1);
    CHECK_EQ(k.count(), 8);
}

static void testScanPerformanceReport()
{
    const QString root = makeRoot(QStringLiteral("scan-perf"));
    const int total = 40;
    for (int i = 0; i < total; ++i) {
        const QString id = QStringLiteral("perf%1").arg(i);
        writePlugin(root, id, baseManifest(id));
    }

    QElapsedTimer timer;

    xpr::Kernel sync;
    timer.start();
    sync.scan(root);
    const qint64 syncMs = timer.elapsed();

    xpr::Kernel async;
    QEventLoop loop;
    QObject::connect(&async, &xpr::Kernel::scanFinished, &loop, &QEventLoop::quit);
    timer.restart();
    async.scanAsync(root);
    QTimer::singleShot(20000, &loop, &QEventLoop::quit);
    loop.exec();
    const qint64 asyncMs = timer.elapsed();

    std::printf("[plugin] 扫描 %d 个插件：同步 %lld ms / 异步 %lld ms（含线程池调度开销）\n",
                total, static_cast<long long>(syncMs), static_cast<long long>(asyncMs));
    CHECK_EQ(async.count(), sync.count());
}

static void testRequiresPluginsEnforced()
{
    const QString root = makeRoot(QStringLiteral("requires-enforce"));

    QJsonObject requiresA;
    requiresA.insert(QStringLiteral("plugins"), QJsonArray{ QStringLiteral("b") });
    QJsonObject a = baseManifest(QStringLiteral("a"));
    a.insert(QStringLiteral("requires"), requiresA);
    writePlugin(root, QStringLiteral("a"), a);
    writePlugin(root, QStringLiteral("b"), baseManifest(QStringLiteral("b")));

    QJsonObject requiresC;
    requiresC.insert(QStringLiteral("plugins"), QJsonArray{ QStringLiteral("z") });
    QJsonObject c = baseManifest(QStringLiteral("c"));
    c.insert(QStringLiteral("requires"), requiresC);
    writePlugin(root, QStringLiteral("c"), c);

    xpr::Kernel k;
    CHECK_EQ(k.scan(root), 3);

    // b 已安装但未启动 → a 拒绝启动并提示依赖未就绪
    QString err;
    CHECK(!k.start(QStringLiteral("a"), &err));
    CHECK(err.contains(QStringLiteral("b")));
    CHECK(err.contains(QStringLiteral("未就绪")));
    CHECK(k.stateOf(QStringLiteral("a")) != xpr::PluginState::Ready);

    // z 未安装 → c 拒绝启动并提示未安装
    err.clear();
    CHECK(!k.start(QStringLiteral("c"), &err));
    CHECK(err.contains(QStringLiteral("未安装")));
    CHECK(k.stateOf(QStringLiteral("c")) != xpr::PluginState::Ready);
}

static void testCommands()
{
    const QString root = makeRoot(QStringLiteral("commands"));

    QJsonObject c1;
    c1.insert(QStringLiteral("name"), QStringLiteral("ping"));
    c1.insert(QStringLiteral("description"), QStringLiteral("判断存活"));
    c1.insert(QStringLiteral("argsHint"), QStringLiteral("[text]"));
    QJsonObject c2;
    c2.insert(QStringLiteral("name"), QStringLiteral("secret"));
    c2.insert(QStringLiteral("permission"), QStringLiteral("Notify"));
    QJsonObject c3;
    c3.insert(QStringLiteral("name"), QStringLiteral("Bad Name")); // 非法名：跳过
    QJsonObject c4;
    c4.insert(QStringLiteral("name"), QStringLiteral("ping")); // 同插件重复：跳过
    QJsonObject contributes;
    contributes.insert(QStringLiteral("commands"), QJsonArray{ c1, c2, c3, c4 });
    QJsonObject a = baseManifest(QStringLiteral("cmda"));
    a.insert(QStringLiteral("permissions"), QJsonArray{ QStringLiteral("Notify") });
    a.insert(QStringLiteral("contributes"), contributes);
    writePlugin(root, QStringLiteral("cmda"), a);

    QJsonObject c5;
    c5.insert(QStringLiteral("name"), QStringLiteral("ping"));
    QJsonObject contributes2;
    contributes2.insert(QStringLiteral("commands"), QJsonArray{ c5 });
    QJsonObject b = baseManifest(QStringLiteral("cmdb"));
    b.insert(QStringLiteral("contributes"), contributes2);
    writePlugin(root, QStringLiteral("cmdb"), b);

    xpr::Kernel k;
    xpr::MemoryTrustStore store;
    k.setTrustStore(&store);
    CHECK_EQ(k.scan(root), 2);

    auto names = [&k]() {
        QStringList n;
        for (const xpr::CommandInfo &c : k.commands()) n.append(c.name);
        return n;
    };

    // 授权前：secret（需 Notify）不出现；ping 出现一次（cmda 先于 cmdb 扫描，重名先者生效）
    QStringList before = names();
    CHECK(before.contains(QStringLiteral("ping")));
    CHECK(!before.contains(QStringLiteral("secret")));
    CHECK(!before.contains(QStringLiteral("bad name")));
    CHECK_EQ(before.count(QStringLiteral("ping")), 1);
    for (const xpr::CommandInfo &c : k.commands()) {
        if (c.name == QStringLiteral("ping")) CHECK_EQ(c.pluginId, QStringLiteral("cmda"));
    }
    // 插件未启动：invokeCommand 返回 false（不回调），不会发请求
    CHECK(!k.invokeCommand(QStringLiteral("cmda"), QStringLiteral("ping"), QString(), QString()));
    // 未授权命令即使插件就绪也拒绝（未注册/命令名不存在 → false）
    CHECK(!k.invokeCommand(QStringLiteral("cmda"), QStringLiteral("secret"), QString(), QString()));

    // 授予 Notify 后：secret 出现在列表
    k.trustWithGrants(QStringLiteral("cmda"), { QStringLiteral("Notify") });
    QStringList after = names();
    CHECK(after.contains(QStringLiteral("secret")));
    CHECK_EQ(after.count(QStringLiteral("ping")), 1);
}

static void testCapabilityProviders()
{
    const QString root = makeRoot(QStringLiteral("capabilities"));

    QJsonObject a = baseManifest(QStringLiteral("capa"));
    a.insert(QStringLiteral("capabilities"),
             QJsonArray{ QStringLiteral("greet"), QStringLiteral("dup") });
    writePlugin(root, QStringLiteral("capa"), a);

    QJsonObject b = baseManifest(QStringLiteral("capb"));
    b.insert(QStringLiteral("capabilities"),
             QJsonArray{ QStringLiteral("dup"), QStringLiteral("other") });
    writePlugin(root, QStringLiteral("capb"), b);

    // 后扫描到的 capc 也声明 greet → 能力名冲突：被忽略（先者生效）
    QJsonObject c = baseManifest(QStringLiteral("capc"));
    c.insert(QStringLiteral("permissions"), QJsonArray{ QStringLiteral("CapabilityCall") });
    c.insert(QStringLiteral("capabilities"), QJsonArray{ QStringLiteral("greet") });
    writePlugin(root, QStringLiteral("capc"), c);

    xpr::Kernel k;
    xpr::MemoryTrustStore store;
    k.setTrustStore(&store);
    CHECK_EQ(k.scan(root), 3);

    const QList<xpr::CapabilityInfo> provs = k.capabilityProviders();
    auto providerOf = [&provs](const QString &name) {
        QString out;
        for (const xpr::CapabilityInfo &ci : provs) {
            if (ci.name == name) out = ci.pluginId;
        }
        return out;
    };
    CHECK(providerOf(QStringLiteral("greet")) == QStringLiteral("capa"));
    CHECK(providerOf(QStringLiteral("dup")) == QStringLiteral("capa"));
    CHECK(providerOf(QStringLiteral("other")) == QStringLiteral("capb"));
    CHECK_EQ(provs.size(), 3); // greet / dup / other；capc 的 greet 冲突被忽略

    // 调用方权限：未信任时 CapabilityCall 未授权；信任并授予后为 true
    CHECK(!k.isAuthorized(QStringLiteral("capc"), QStringLiteral("CapabilityCall")));
    k.trustWithGrants(QStringLiteral("capc"), { QStringLiteral("CapabilityCall") });
    CHECK(k.isAuthorized(QStringLiteral("capc"), QStringLiteral("CapabilityCall")));
}

static void writeDevPlugin(const QString &dir, const QJsonObject &manifest)
{
    QDir().mkpath(dir);
    QFile f(dir + QStringLiteral("/plugin.json"));
    CHECK(f.open(QIODevice::WriteOnly));
    f.write(QJsonDocument(manifest).toJson());
    f.close();
    QFile e(dir + QStringLiteral("/run.exe"));
    CHECK(e.open(QIODevice::WriteOnly));
    e.write("x");
    e.close();
}

static void testDevDirs()
{
    const QString root = makeRoot(QStringLiteral("devdirs-main"));
    // ExPlugin 下没有插件；插件来自 --plugin-dev-dir（未打包目录）
    const QString devDir = root + QStringLiteral("/devsrc/mydev");
    writeDevPlugin(devDir, baseManifest(QStringLiteral("mydev")));

    xpr::Kernel k;
    CHECK(!k.traceEnabled());
    k.setTraceEnabled(true);
    CHECK(k.traceEnabled());

    k.setDevDirs({ devDir }); // 单个插件目录形态
    CHECK_EQ(k.scan(root), 1);
    CHECK(k.findById(QStringLiteral("mydev")).valid);

    // 父目录形态：子目录各含 plugin.json
    const QString devParent = root + QStringLiteral("/devparent");
    writeDevPlugin(devParent + QStringLiteral("/a"), baseManifest(QStringLiteral("dev-a")));
    writeDevPlugin(devParent + QStringLiteral("/b"), baseManifest(QStringLiteral("dev-b")));
    k.setDevDirs({ devParent });
    CHECK_EQ(k.scan(root), 2);
    CHECK(k.findById(QStringLiteral("dev-a")).valid);
    CHECK(k.findById(QStringLiteral("dev-b")).valid);

    // 关闭开发者目录后重新扫描 → dev 插件被移除
    k.setDevDirs({});
    k.scan(root);
    CHECK(!k.findById(QStringLiteral("dev-a")).valid);
    CHECK(k.removedIds().contains(QStringLiteral("dev-a")));
}

static void testMessageActions()
{
    const QString root = makeRoot(QStringLiteral("message-actions"));
    QJsonObject a1; a1.insert("id", "translate"); a1.insert("title", "翻译"); a1.insert("permission", "Notify");
    QJsonObject a2; a2.insert("id", "summarize"); a2.insert("title", "总结");
    QJsonObject a3; a3.insert("id", "Bad Id!"); a3.insert("title", "x");
    QJsonObject a4; a4.insert("id", "translate"); a4.insert("title", "dup");
    QJsonObject contributes; contributes.insert("messageActions", QJsonArray{ a1, a2, a3, a4 });
    QJsonObject ma = baseManifest(QStringLiteral("acta"));
    ma.insert("permissions", QJsonArray{ QStringLiteral("Notify") });
    ma.insert("contributes", contributes);
    writePlugin(root, QStringLiteral("acta"), ma);

    QJsonObject a5; a5.insert("id", "summarize"); a5.insert("title", "dup2");
    QJsonObject c2; c2.insert("messageActions", QJsonArray{ a5 });
    QJsonObject mb = baseManifest(QStringLiteral("actb"));
    mb.insert("contributes", c2);
    writePlugin(root, QStringLiteral("actb"), mb);

    xpr::Kernel k;
    xpr::MemoryTrustStore store;
    k.setTrustStore(&store);
    CHECK_EQ(k.scan(root), 2);

    auto ids = [&k]() {
        QStringList n;
        for (const xpr::MessageActionInfo &a : k.messageActions()) n.append(a.id);
        return n;
    };
    CHECK(ids().contains(QStringLiteral("summarize")));
    CHECK(!ids().contains(QStringLiteral("translate")));
    CHECK(!ids().contains(QStringLiteral("bad id!")));

    k.trustWithGrants(QStringLiteral("acta"), QStringList{ QStringLiteral("Notify") });
    CHECK(ids().contains(QStringLiteral("translate")));
    CHECK_EQ(ids().count(QStringLiteral("translate")), 1);
    for (const xpr::MessageActionInfo &a : k.messageActions()) {
        if (a.id == QStringLiteral("translate") || a.id == QStringLiteral("summarize"))
            CHECK_EQ(a.pluginId, QStringLiteral("acta"));
    }

    CHECK(!k.invokeMessageAction(QStringLiteral("acta"), QStringLiteral("translate"), QJsonObject{{QStringLiteral("id"), QStringLiteral("m1")}}));
    CHECK(!k.invokeMessageAction(QStringLiteral("acta"), QStringLiteral("nope"), QJsonObject()));
    CHECK(!k.invokeMessageAction(QStringLiteral("acta"), QStringLiteral("summarize"), QJsonObject()));
    // 交互式卡片：未就绪/无插件时 invokeCardAction 返回 false
    CHECK(!k.invokeCardAction(QStringLiteral("acta"), QStringLiteral("approve"), QStringLiteral("m1"), QStringLiteral("#general")));
}

static void testComposerToolbarSlot()
{
    const QString root = makeRoot(QStringLiteral("composer-toolbar"));
    QJsonObject tb;
    tb.insert("id", "t1");
    tb.insert("slot", "ChatComposerToolbar");
    tb.insert("label", "插入签名");
    tb.insert("action", "insert-sign");
    QJsonObject sm;
    sm.insert("id", "s1");
    sm.insert("label", "打开状态");
    sm.insert("slot", "MenuServices");
    sm.insert("action", "status");
    QJsonObject contributes;
    contributes.insert("menus", QJsonArray{ tb, sm });
    QJsonObject m = baseManifest(QStringLiteral("toolbar"));
    m.insert("contributes", contributes);
    writePlugin(root, QStringLiteral("toolbar"), m);

    tychat::PluginManager mgr;
    CHECK_EQ(mgr.scan(root), 1);
    const auto toolbarItems = mgr.slotItems(QStringLiteral("ChatComposerToolbar"));
    CHECK(toolbarItems.size() == 1);
    CHECK(toolbarItems.first().first.id == QStringLiteral("toolbar"));
    CHECK(toolbarItems.first().second.label == QStringLiteral("插入签名"));
    CHECK(toolbarItems.first().second.action == QStringLiteral("insert-sign"));
    CHECK(toolbarItems.first().second.slot == QStringLiteral("ChatComposerToolbar"));
    const auto serviceItems = mgr.slotItems(QStringLiteral("MenuServices"));
    CHECK(serviceItems.size() == 1);
    CHECK(serviceItems.first().second.label == QStringLiteral("打开状态"));
    CHECK(serviceItems.first().second.slot == QStringLiteral("MenuServices"));
}

static void testThemes()
{
    const QString root = makeRoot(QStringLiteral("themes"));
    QJsonObject c1;
    c1.insert("id", "night");
    c1.insert("name", "夜空");
    c1.insert("base", "light");
    c1.insert("colors", QJsonObject{{"windowBg", "#112233"}, {"accent", "#445566"},
                                    {"unknownField", "#000000"}, {"border", "not-a-color"}});
    QJsonObject c2; c2.insert("id", "Bad Id"); c2.insert("colors", QJsonObject{{"text", "#ffffff"}});
    QJsonObject c3; c3.insert("id", "empty"); c3.insert("colors", QJsonObject{{"bogus", "#ffffff"}});
    QJsonObject c4; c4.insert("id", "night"); c4.insert("colors", QJsonObject{{"text", "#000000"}}); // 重名
    QJsonObject contributes; contributes.insert("themes", QJsonArray{ c1, c2, c3, c4 });
    QJsonObject m = baseManifest(QStringLiteral("themep"));
    m.insert("contributes", contributes);
    writePlugin(root, QStringLiteral("themep"), m);

    xpr::Kernel k;
    xpr::MemoryTrustStore store;
    k.setTrustStore(&store);
    CHECK_EQ(k.scan(root), 1);
    const xpr::Manifest *mp = nullptr;
    for (const xpr::Manifest &mm : k.manifests()) {
        if (mm.id == QStringLiteral("themep")) { mp = &mm; break; }
    }
    CHECK(mp != nullptr);
    if (!mp) return;
    const auto &themes = mp->themes;
    CHECK(themes.size() == 1);
    CHECK(themes.at(0).id == QStringLiteral("night"));
    CHECK(themes.at(0).name == QStringLiteral("夜空"));
    CHECK(themes.at(0).base == QStringLiteral("light"));
    CHECK(themes.at(0).colors.size() == 2);
    CHECK(themes.at(0).colors.value(QStringLiteral("windowBg")) == QStringLiteral("#112233"));
    CHECK(themes.at(0).colors.value(QStringLiteral("accent")) == QStringLiteral("#445566"));
    CHECK(!themes.at(0).colors.contains(QStringLiteral("unknownField")));
    CHECK(!themes.at(0).colors.contains(QStringLiteral("border")));
}

int runPluginTests()
{
    testEmptyDir();
    testValidPlugin();
    testMissingFields();
    testEntryMissing();
    testPathTraversal();
    testBadJson();
    testMultiplePlugins();
    testNoExPluginDir();
    testUiInjection();
    testPanelMissing();
    testExpandPath();

    testApiVersionDefaultsToOne();
    testApiVersionTooNew();
    testLegacyTypeMapping();
    testDuplicateId();
    testV2Manifest();
    testBuiltinRendererMapping();
    testPanelTraversalRejected();
    testSiblingPrefixTraversal();
    testStdioDefaultsToInherit();
    testScanIsReconcile();
    testRemovedPlugin();
    testDependencyCycle();
    testRequiresPluginsEnforced();
    testCommands();
    testMessageActions();
    testComposerToolbarSlot();
    testThemes();
    testCapabilityProviders();
    testDevDirs();
    testExpandPathVariables();
    testAsyncScanMatchesSync();
    testAsyncScanNewBatchWins();
    testScanPerformanceReport();
    testRealPluginSamples();

    std::printf("[plugin] 通过 %d 项，失败 %d 项\n", g_pass, g_fail);
    return g_fail;
}
