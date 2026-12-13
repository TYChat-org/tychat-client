// PluginManager 测试：清单解析、校验、路径穿越防护。

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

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
        const QString entry = manifest.value(QStringLiteral("entry")).toString();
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

    std::printf("[plugin] 通过 %d 项，失败 %d 项\n", g_pass, g_fail);
    return g_fail;
}
