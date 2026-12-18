// M4.5 测试：信任状态、存储后端、清单变更检测、确认框文案。

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

#include <cstdio>

#include "core/PluginManager.h"
#include "ui/PluginTrust.h"
#include "xpr/Kernel.h"
#include "xpr/TrustStore.h"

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
// TrustInfo 纯逻辑
// ---------------------------------------------------------------------------

static void testTrustInfoStates()
{
    xpr::TrustInfo fresh;
    fresh.currentHash = QStringLiteral("h1");
    CHECK(fresh.needsConfirm());
    CHECK(!fresh.changed());
    CHECK(!fresh.trusted());

    xpr::TrustInfo matched;
    matched.storedHash = QStringLiteral("h1");
    matched.currentHash = QStringLiteral("h1");
    CHECK(matched.trusted());
    CHECK(!matched.needsConfirm());
    CHECK(!matched.changed());

    xpr::TrustInfo drift;
    drift.storedHash = QStringLiteral("old");
    drift.currentHash = QStringLiteral("new");
    CHECK(!drift.trusted());
    CHECK(drift.needsConfirm());
    CHECK(drift.changed());
}

// ---------------------------------------------------------------------------
// 存储后端
// ---------------------------------------------------------------------------

static void testMemoryTrustStore()
{
    xpr::MemoryTrustStore store;
    CHECK(store.record(QStringLiteral("p")).hash.isEmpty());

    xpr::TrustRecord rec;
    rec.hash = QStringLiteral("h");
    rec.grants = {QStringLiteral("ChatRead"), QStringLiteral("Notify")};
    store.save(QStringLiteral("p"), rec);

    const xpr::TrustRecord loaded = store.record(QStringLiteral("p"));
    CHECK_EQ(loaded.hash, QStringLiteral("h"));
    CHECK_EQ(loaded.grants.size(), 2);
    CHECK(loaded.grants.contains(QStringLiteral("Notify")));
    CHECK(loaded.trustedFor(QStringLiteral("h")));
    CHECK(!loaded.trustedFor(QStringLiteral("other")));

    store.clear(QStringLiteral("p"));
    CHECK(store.record(QStringLiteral("p")).hash.isEmpty());
}

static void testSettingsTrustStore()
{
    const QString tmpDir = QDir(QCoreApplication::applicationDirPath())
                               .absoluteFilePath(QStringLiteral("../../tmp"));
    QDir().mkpath(tmpDir);
    const QString ini = QDir(tmpDir).absoluteFilePath(QStringLiteral("trust-test.ini"));
    QFile::remove(ini);

    {
        xpr::SettingsTrustStore store(ini);
        xpr::TrustRecord rec;
        rec.hash = QStringLiteral("abc123");
        rec.grants = {QStringLiteral("ChatRead")};
        store.save(QStringLiteral("plug"), rec);
        CHECK_EQ(store.record(QStringLiteral("plug")).hash, QStringLiteral("abc123"));
    }

    // 重新打开确认落盘（含授权列表）
    {
        xpr::SettingsTrustStore store(ini);
        const xpr::TrustRecord loaded = store.record(QStringLiteral("plug"));
        CHECK_EQ(loaded.hash, QStringLiteral("abc123"));
        CHECK(loaded.grants.contains(QStringLiteral("ChatRead")));

        store.clear(QStringLiteral("plug"));
        CHECK(store.record(QStringLiteral("plug")).hash.isEmpty());
        CHECK(store.record(QStringLiteral("plug")).grants.isEmpty());
    }

    QFile::remove(ini);
}

// ---------------------------------------------------------------------------
// Kernel 集成：清单变了要重新确认
// ---------------------------------------------------------------------------

static QString makePluginRoot(const QString &name)
{
    const QString base = QDir(QCoreApplication::applicationDirPath())
                             .absoluteFilePath(QStringLiteral("../../tmp/trust-test"));
    const QString root = base + QLatin1Char('/') + name;
    QDir(root).removeRecursively();
    QDir().mkpath(root + QStringLiteral("/ExPlugin/demo"));
    return root;
}

static void writeManifest(const QString &root, const QJsonObject &manifest)
{
    QFile f(root + QStringLiteral("/ExPlugin/demo/plugin.json"));
    f.open(QIODevice::WriteOnly);
    f.write(QJsonDocument(manifest).toJson());
    f.close();

    QFile entry(root + QStringLiteral("/ExPlugin/demo/run.exe"));
    entry.open(QIODevice::WriteOnly);
    entry.write("x");
    entry.close();
}

static QJsonObject baseManifest()
{
    QJsonObject o;
    o.insert(QStringLiteral("id"), QStringLiteral("demo"));
    o.insert(QStringLiteral("name"), QStringLiteral("演示"));
    o.insert(QStringLiteral("version"), QStringLiteral("1.0.0"));
    o.insert(QStringLiteral("type"), QStringLiteral("tool"));
    o.insert(QStringLiteral("entry"), QStringLiteral("run.exe"));
    return o;
}

static void testKernelTrustFlow()
{
    const QString root = makePluginRoot(QStringLiteral("flow"));
    writeManifest(root, baseManifest());

    xpr::Kernel kernel;
    xpr::MemoryTrustStore store;
    kernel.setTrustStore(&store);

    CHECK_EQ(kernel.scan(root), 1);

    // 首次：需要确认，且不是「变更」
    xpr::TrustInfo info = kernel.trustInfo(QStringLiteral("demo"));
    CHECK(info.needsConfirm());
    CHECK(!info.changed());
    CHECK(!info.currentHash.isEmpty());

    // 信任后：通过
    kernel.trust(QStringLiteral("demo"));
    info = kernel.trustInfo(QStringLiteral("demo"));
    CHECK(info.trusted());

    // 清单变了：变成「变更后需重新确认」
    QJsonObject changed = baseManifest();
    changed.insert(QStringLiteral("description"), QStringLiteral("升级了"));
    writeManifest(root, changed);

    CHECK_EQ(kernel.scan(root), 1);
    info = kernel.trustInfo(QStringLiteral("demo"));
    CHECK(info.needsConfirm());
    CHECK(info.changed());

    // 再次信任后又通过
    kernel.trust(QStringLiteral("demo"));
    CHECK(kernel.trustInfo(QStringLiteral("demo")).trusted());

    // 撤销
    kernel.revokeTrust(QStringLiteral("demo"));
    info = kernel.trustInfo(QStringLiteral("demo"));
    CHECK(info.needsConfirm());
    CHECK(!info.changed());
}

// ---------------------------------------------------------------------------
// 确认框文案
// ---------------------------------------------------------------------------

static void testTrustPromptText()
{
    PluginInfo plugin;
    plugin.id = QStringLiteral("demo");
    plugin.name = QStringLiteral("演示插件");
    plugin.version = QStringLiteral("1.2.3");
    plugin.permissions = {QStringLiteral("ChatRead"), QStringLiteral("ChatSendAsUser")};

    const QString html = formatTrustPrompt(plugin, QStringLiteral("abcdef0123456789xxxx"), false);
    CHECK(html.contains(QStringLiteral("演示插件")));
    CHECK(html.contains(QStringLiteral("读取会话列表与历史消息")));
    CHECK(html.contains(QStringLiteral("以你的身份发送消息")));
    CHECK(html.contains(QStringLiteral("abcdef0123456789")));
    CHECK(!html.contains(QStringLiteral("不一致")));

    // 变更时要有醒目提示
    const QString changedHtml = formatTrustPrompt(plugin, QStringLiteral("deadbeef"), true);
    CHECK(changedHtml.contains(QStringLiteral("不一致")));
}

static void testPermissionLabels()
{
    CHECK_EQ(permissionLabel(QStringLiteral("ChatRead")),
             QStringLiteral("读取会话列表与历史消息"));
    CHECK_EQ(permissionLabel(QStringLiteral("NetListen:8418")),
             QStringLiteral("在网络上监听端口"));
    CHECK_EQ(permissionLabel(QStringLiteral("something.custom")),
             QStringLiteral("something.custom"));
}

static void testTrustWithGrants()
{
    const QString root = makePluginRoot(QStringLiteral("grants"));
    QJsonObject m = baseManifest();
    m.insert(QStringLiteral("permissions"),
             QJsonArray{ QStringLiteral("ChatRead"), QStringLiteral("ChatSendAsUser"),
                         QStringLiteral("Notify") });
    writeManifest(root, m);

    xpr::Kernel kernel;
    xpr::MemoryTrustStore store;
    kernel.setTrustStore(&store);
    CHECK_EQ(kernel.scan(root), 1);

    // 只授予 ChatRead：其余权限不可用（包括默认不勾选的 ChatSendAsUser）
    kernel.trustWithGrants(QStringLiteral("demo"), { QStringLiteral("ChatRead") });
    CHECK(kernel.trustInfo(QStringLiteral("demo")).trusted());
    CHECK(kernel.isAuthorized(QStringLiteral("demo"), QStringLiteral("ChatRead")));
    CHECK(!kernel.isAuthorized(QStringLiteral("demo"), QStringLiteral("ChatSendAsUser")));
    CHECK(!kernel.isAuthorized(QStringLiteral("demo"), QStringLiteral("Notify")));

    // 未在清单声明的权限即使调用方传了也不会写入授权
    kernel.trustWithGrants(QStringLiteral("demo"),
                           { QStringLiteral("ChatRead"), QStringLiteral("FsWriteAppdata") });
    CHECK(!kernel.isAuthorized(QStringLiteral("demo"), QStringLiteral("FsWriteAppdata")));
    CHECK(kernel.isAuthorized(QStringLiteral("demo"), QStringLiteral("ChatRead")));

    // 空列表 = 信任清单但不授予任何权限
    kernel.trustWithGrants(QStringLiteral("demo"), {});
    CHECK(kernel.trustInfo(QStringLiteral("demo")).trusted());
    CHECK(!kernel.isAuthorized(QStringLiteral("demo"), QStringLiteral("ChatRead")));
    CHECK(!kernel.isAuthorized(QStringLiteral("demo"), QStringLiteral("ChatSendAsUser")));

    // 旧 trust() 仍授予全部声明权限（兼容行为）
    kernel.trust(QStringLiteral("demo"));
    CHECK(kernel.isAuthorized(QStringLiteral("demo"), QStringLiteral("ChatSendAsUser")));
}

static void testGrantDefaults()
{
    CHECK(!defaultGrantChecked(QStringLiteral("ChatSendAsUser"), false, nullptr));
    CHECK(defaultGrantChecked(QStringLiteral("ChatRead"), false, nullptr));
    CHECK(!defaultGrantChecked(QStringLiteral("ChatRead"), true, nullptr));
    CHECK(!defaultGrantChecked(QStringLiteral("ChatSendAsUser"), true, nullptr));
    const QStringList prev{ QStringLiteral("Notify") };
    CHECK(defaultGrantChecked(QStringLiteral("Notify"), true, &prev));
    CHECK(!defaultGrantChecked(QStringLiteral("ChatRead"), true, &prev));
}

static void testCodeChangeInvalidatesTrust()
{
    const QString root = makePluginRoot(QStringLiteral("codechange"));
    QJsonObject m = baseManifest();
    m.insert(QStringLiteral("permissions"), QJsonArray{ QStringLiteral("ChatRead") });
    writeManifest(root, m);

    xpr::Kernel kernel;
    xpr::MemoryTrustStore store;
    kernel.setTrustStore(&store);
    CHECK_EQ(kernel.scan(root), 1);

    kernel.trustWithGrants(QStringLiteral("demo"), { QStringLiteral("ChatRead") });
    const QString h1 = kernel.trustInfo(QStringLiteral("demo")).currentHash;
    CHECK(kernel.trustInfo(QStringLiteral("demo")).trusted());
    CHECK(kernel.isAuthorized(QStringLiteral("demo"), QStringLiteral("ChatRead")));

    // 只改代码文件（plugin.json 不变）→ 内容指纹变、信任失效
    {
        QFile f(root + QStringLiteral("/ExPlugin/demo/run.exe"));
        CHECK(f.open(QIODevice::WriteOnly));
        f.write("changed-code");
        f.close();
    }
    CHECK_EQ(kernel.scan(root), 1);
    const xpr::TrustInfo afterCode = kernel.trustInfo(QStringLiteral("demo"));
    CHECK(afterCode.currentHash != h1);
    CHECK(afterCode.changed());
    CHECK(!afterCode.trusted());
    CHECK(!kernel.isAuthorized(QStringLiteral("demo"), QStringLiteral("ChatRead")));
    CHECK_EQ(kernel.stateOf(QStringLiteral("demo")), xpr::PluginState::NeedsRestart);

    // 重新确认后，运行期数据（settings/）与隐藏文件变化不影响指纹
    kernel.trustWithGrants(QStringLiteral("demo"), { QStringLiteral("ChatRead") });
    QDir().mkpath(root + QStringLiteral("/ExPlugin/demo/settings"));
    {
        QFile s(root + QStringLiteral("/ExPlugin/demo/settings/hub.log"));
        CHECK(s.open(QIODevice::WriteOnly));
        s.write("runtime log");
        s.close();
        QFile h(root + QStringLiteral("/ExPlugin/demo/.cache"));
        CHECK(h.open(QIODevice::WriteOnly));
        h.write("hidden");
        h.close();
    }
    CHECK_EQ(kernel.scan(root), 1);
    CHECK(kernel.trustInfo(QStringLiteral("demo")).trusted());
    CHECK(kernel.isAuthorized(QStringLiteral("demo"), QStringLiteral("ChatRead")));
}

int runM45Tests()
{
    testTrustInfoStates();
    testMemoryTrustStore();
    testSettingsTrustStore();
    testKernelTrustFlow();
    testTrustWithGrants();
    testTrustPromptText();
    testPermissionLabels();
    testGrantDefaults();
    testCodeChangeInvalidatesTrust();

    std::printf("[m4.5] 通过 %d 项，失败 %d 项\n", g_pass, g_fail);
    return g_fail;
}
