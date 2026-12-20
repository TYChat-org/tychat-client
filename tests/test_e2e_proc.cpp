// 真进程 e2e：宿主 HostCommandInvoke → 插件 HostCapabilityCall → 提供者 HostCapabilityInvoke → 回包。

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QStandardPaths>
#include <QProcess>
#include <QEventLoop>
#include <QTimer>
#include <cstdio>
#include <functional>

#include "core/Diagnostics.h"
#include "core/PluginManager.h"
#include "xpr/HostCallbacks.h"
#include "xpr/Kernel.h"
#include "xpr/TrustStore.h"


static int g_e2e_pass = 0;
static int g_e2e_fail = 0;

#define CHECK(cond)                                                               \
    do {                                                                          \
        if (cond) { ++g_e2e_pass; }                                              \
        else {                                                                    \
            ++g_e2e_fail;                                                         \
            std::fprintf(stderr, "FAIL  e2e line %d : %s\n", __LINE__, #cond);   \
        }                                                                         \
    } while (0)

static QString findNode()
{
    const QString p = QStandardPaths::findExecutable(QStringLiteral("node"));
    if (!p.isEmpty()) return p;
    for (const QString &c : {QStringLiteral("D:/Program Files/nodejs/node.exe"),
                             QStringLiteral("C:/Program Files/nodejs/node.exe")}) {
        if (QFileInfo::exists(c)) return c;
    }
    return QString();
}

static bool writeFile(const QString &path, const QByteArray &data)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return false;
    return f.write(data) == data.size();
}

static QJsonObject manifest(const QString &id, const QJsonArray &permissions, const QJsonArray &capabilities,
                            const QJsonObject &contributes = QJsonObject())
{
    QJsonObject o;
    o.insert(QStringLiteral("apiVersion"), 1);
    o.insert(QStringLiteral("id"), id);
    o.insert(QStringLiteral("name"), id);
    o.insert(QStringLiteral("version"), QStringLiteral("1.0.0"));
    o.insert(QStringLiteral("permissions"), permissions);
    o.insert(QStringLiteral("capabilities"), capabilities);
    if (!contributes.isEmpty()) o.insert(QStringLiteral("contributes"), contributes);
    QJsonObject rt;
    rt.insert(QStringLiteral("type"), QStringLiteral("process"));
    rt.insert(QStringLiteral("entry"), QStringLiteral("node.exe"));
    rt.insert(QStringLiteral("args"), QJsonArray{QStringLiteral("main.cjs")});
    rt.insert(QStringLiteral("stdio"), QStringLiteral("rpc"));
    rt.insert(QStringLiteral("readyTimeoutMs"), 8000);
    o.insert(QStringLiteral("runtime"), rt);
    return o;
}

static bool waitUntil(const std::function<bool()> &cond, int ms = 8000)
{
    if (cond()) return true;
    QEventLoop loop;
    QTimer timer;
    timer.setInterval(25);
    QObject::connect(&timer, &QTimer::timeout, &loop, [&]() {
        if (cond()) loop.quit();
    });
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    timer.start();
    loop.exec();
    return cond();
}

static bool canSpawnE2E()
{
    QProcess probe;
    probe.setProgram(QStringLiteral("C:/Windows/System32/cmd.exe"));
    probe.setArguments({QStringLiteral("/c"), QStringLiteral("exit 0")});
    probe.start();
    const bool ok = probe.waitForStarted(2000);
    if (ok) probe.waitForFinished(2000);
    return ok;
}

int runE2EProcessTests()
{
    // 受限沙箱里 QProcess 管道建不起来（与 test_rpc.cpp 的 canSpawnProcess 同理）：跳过而不是判失败
    if (!canSpawnE2E()) {
        std::printf("[e2e-proc] 跳过（当前环境无法创建子进程管道，请在桌面环境复跑）\n");
        return 0;
    }
    const QString node = findNode();
    if (node.isEmpty()) {
        std::printf("[e2e-proc] 跳过（找不到 node.exe）\n");
        return 0;
    }

    const QString root = QDir(QCoreApplication::applicationDirPath())
                             .absoluteFilePath(QStringLiteral("../../tmp/pkg-test/e2e-proc"));
    QDir(root).removeRecursively();
    if (!QDir().mkpath(root)) {
        std::printf("[e2e-proc] 跳过（无法创建临时目录 %s）\n", qPrintable(root));
        return 0;
    }

    const QString provDir = root + QStringLiteral("/ExPlugin/e2eprov");
    const QString callDir = root + QStringLiteral("/ExPlugin/e2ecaller");
    QDir().mkpath(provDir);
    QDir().mkpath(callDir);
    for (const QString &d : {provDir, callDir}) {
        if (!QFileInfo::exists(d + QStringLiteral("/node.exe"))) CHECK(QFile::copy(node, d + QStringLiteral("/node.exe")));
    }

    const QByteArray provJs = R"JS(
const readline = require('node:readline');
const send = (o) => process.stdout.write(JSON.stringify(o) + '\n');
const rl = readline.createInterface({ input: process.stdin });
rl.on('line', (line) => {
  let msg; try { msg = JSON.parse(line); } catch { return; }
  if (msg.method === 'HostCapabilityInvoke') {
    const p = (msg.params && msg.params.params) || {};
    send({ jsonrpc: '2.0', id: msg.id, result: { value: 'echo:' + String(p.text || ''), caller: (msg.params && msg.params.caller) || '' } });
  }
});
send({ jsonrpc: '2.0', id: 'hello', method: 'PluginHello', params: { apiVersion: 1, pluginVersion: '1.0.0' } });
)JS";

    const QByteArray callJs = R"JS(
const readline = require('node:readline');
const send = (o) => process.stdout.write(JSON.stringify(o) + '\n');
let nextId = 1000;
const pending = new Map();
function request(method, params) {
  return new Promise((resolve, reject) => {
    const id = nextId++;
    pending.set(id, { resolve, reject });
    send({ jsonrpc: '2.0', id, method, params });
  });
}
const rl = readline.createInterface({ input: process.stdin });
rl.on('line', (line) => {
  let msg; try { msg = JSON.parse(line); } catch { return; }
  if (msg.method === undefined && msg.id !== undefined && pending.has(msg.id)) {
    const p = pending.get(msg.id); pending.delete(msg.id);
    if (msg.error) p.reject(new Error(msg.error.message || 'err')); else p.resolve(msg.result);
    return;
  }
  if (msg.method === 'HostCommandInvoke') {
    const id = msg.id;
    const params = msg.params || {};
    const cmd = String(params.command || '');
    (async () => {
      if (cmd !== 'run') { send({ jsonrpc: '2.0', id, result: { handled: true } }); return; }
      const r = await request('HostCapabilityCall', { capability: 'e2eecho', params: { text: String(params.args || '') } });
      send({ jsonrpc: '2.0', id, result: { text: 'hostcmd:' + JSON.stringify(r) } });
    })().catch((e) => send({ jsonrpc: '2.0', id, error: { code: -32000, message: String((e && e.message) || e) } }));
  }
});
send({ jsonrpc: '2.0', id: 'hello', method: 'PluginHello', params: { apiVersion: 1, pluginVersion: '1.0.0' } });
)JS";

    CHECK(writeFile(provDir + QStringLiteral("/plugin.json"),
                    QJsonDocument(manifest(QStringLiteral("e2eprov"), QJsonArray{}, QJsonArray{QStringLiteral("e2eecho")})).toJson()));
    CHECK(writeFile(provDir + QStringLiteral("/main.cjs"), provJs));
    QJsonObject command;
    command.insert(QStringLiteral("name"), QStringLiteral("run"));
    QJsonObject contributes;
    contributes.insert(QStringLiteral("commands"), QJsonArray{command});
    CHECK(writeFile(callDir + QStringLiteral("/plugin.json"),
                    QJsonDocument(manifest(QStringLiteral("e2ecaller"), QJsonArray{QStringLiteral("CapabilityCall")},
                                           QJsonArray{}, contributes)).toJson()));
    CHECK(writeFile(callDir + QStringLiteral("/main.cjs"), callJs));

    xpr::Kernel k;
    xpr::MemoryTrustStore store;
    k.setTrustStore(&store);
    CHECK(k.scan(root) == 2);
    k.trustWithGrants(QStringLiteral("e2eprov"), QStringList());
    k.trustWithGrants(QStringLiteral("e2ecaller"), QStringList{QStringLiteral("CapabilityCall")});

    QString err;
    const bool s1 = k.start(QStringLiteral("e2eprov"), &err);
    if (!s1) std::fprintf(stderr, "e2e: start provider failed: %s\n", qPrintable(err));
    CHECK(s1);
    err.clear();
    const bool s2 = k.start(QStringLiteral("e2ecaller"), &err);
    if (!s2) std::fprintf(stderr, "e2e: start caller failed: %s\n", qPrintable(err));
    CHECK(s2);
    const bool ready = waitUntil([&]() {
        return k.stateOf(QStringLiteral("e2eprov")) == xpr::PluginState::Ready
            && k.stateOf(QStringLiteral("e2ecaller")) == xpr::PluginState::Ready;
    });
    if (!ready) {
        std::fprintf(stderr, "e2e: not ready (prov=%d caller=%d)\n",
                     int(k.stateOf(QStringLiteral("e2eprov"))), int(k.stateOf(QStringLiteral("e2ecaller"))));
    }
    CHECK(ready);

    if (ready) {
        bool done = false, okRes = false;
        QString text;
        const bool invoked = k.invokeCommand(
            QStringLiteral("e2ecaller"), QStringLiteral("run"), QStringLiteral("hi"), QString(),
            [&](bool ok, const QJsonObject &result) {
                done = true;
                okRes = ok;
                text = result.value(QStringLiteral("text")).toString();
            });
        CHECK(invoked);
        CHECK(waitUntil([&]() { return done; }, 12000));
        CHECK(okRes);
        CHECK(text.contains(QStringLiteral("echo:hi")));
        CHECK(text.contains(QStringLiteral("e2ecaller")));
        if (!text.contains(QStringLiteral("echo:hi")))
            std::fprintf(stderr, "e2e: unexpected result: %s (ok=%d)\n", qPrintable(text), int(okRes));
    }

    k.stop(QStringLiteral("e2ecaller"));
    k.stop(QStringLiteral("e2eprov"));

    // ---- 成功权限调用 → AuditLog → 诊断包 端到端（P2 §4.3 收尾）----
    {
        const QString auditDir = root + QStringLiteral("/ExPlugin/e2eaudit");
        QDir().mkpath(auditDir);
        if (!QFileInfo::exists(auditDir + QStringLiteral("/node.exe")))
            CHECK(QFile::copy(node, auditDir + QStringLiteral("/node.exe")));
        const QByteArray auditJs = R"JS(
const send = (o) => process.stdout.write(JSON.stringify(o) + '\n');
const readline = require('node:readline');
const rl = readline.createInterface({ input: process.stdin });
rl.on('line', (line) => {
  let msg; try { msg = JSON.parse(line); } catch { return; }
  // 客户端进程插件没有 Activate 请求：握手 = 插件发 PluginHello、内核回 result；等握手回包后再发受权限调用
  if (msg.method === undefined && msg.id === 'hello') {
    setTimeout(() => {
      send({ jsonrpc: '2.0', id: 2001, method: 'HostNotify', params: { title: '审计测试', body: '来自 e2eaudit' } });
    }, 50);
  } else if (msg.method === 'HostShutdown') {
    process.exit(0);
  }
});
send({ jsonrpc: '2.0', id: 'hello', method: 'PluginHello', params: { apiVersion: 1, pluginVersion: '1.0.0' } });
)JS";
        CHECK(writeFile(auditDir + QStringLiteral("/plugin.json"),
                        QJsonDocument(manifest(QStringLiteral("e2eaudit"), QJsonArray{QStringLiteral("Notify")},
                                               QJsonArray{})).toJson()));
        CHECK(writeFile(auditDir + QStringLiteral("/main.cjs"), auditJs));

        const QString oldOrg = QCoreApplication::organizationName();
        const QString oldApp = QCoreApplication::applicationName();
        QCoreApplication::setOrganizationName(QStringLiteral("TYChat-Tests"));
        QCoreApplication::setApplicationName(QStringLiteral("tychat-e2e-audit"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        const QString cfgDir = QDir(QCoreApplication::applicationDirPath())
                                   .absoluteFilePath(QStringLiteral("../../tmp/e2e-audit-settings"));
        QDir(cfgDir).removeRecursively();
        QDir().mkpath(cfgDir);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, cfgDir);

        tychat::PluginManager mgr;
        xpr::HostCallbacks cb;
        cb.notify = [](const QString &, const QString &, const QString &) {};
        mgr.setHostCallbacks(cb);
        CHECK(mgr.scan(root) == 3);
        const tychat::PluginInfo ai = mgr.findById(QStringLiteral("e2eaudit"));
        CHECK(ai.valid);
        mgr.trustWithGrants(QStringLiteral("e2eaudit"), QStringList{QStringLiteral("Notify")});
        QString err2;
        mgr.setTraceEnabled(true);
        CHECK(mgr.launch(ai, &err2));
        CHECK(waitUntil([&]() { return mgr.stateOf(QStringLiteral("e2eaudit")) == xpr::PluginState::Ready; }, 8000));
        auto auditHit = [&mgr]() {
            for (const QJsonValue &v : mgr.auditJson()) {
                const QJsonObject o = v.toObject();
                if (o.value(QStringLiteral("pluginId")).toString() == QStringLiteral("e2eaudit")
                    && o.value(QStringLiteral("method")).toString() == QStringLiteral("HostNotify")
                    && o.value(QStringLiteral("permission")).toString() == QStringLiteral("Notify")
                    && o.value(QStringLiteral("ok")).toBool())
                    return true;
            }
            return false;
        };
        const bool hit = waitUntil(auditHit, 8000);
        if (!hit) {
            std::fprintf(stderr, "e2e-audit: audit=%s\n",
                         QJsonDocument(mgr.auditJson()).toJson(QJsonDocument::Compact).constData());
            std::fprintf(stderr, "e2e-audit: log=%s\n",
                         mgr.logOf(QStringLiteral("e2eaudit")).join(QLatin1String("\n")).toUtf8().constData());
        }
        CHECK(hit);
        const QString zipPath = cfgDir + QStringLiteral("/diag-e2e.zip");
        QString derr;
        CHECK(tychat::Diagnostics::exportBundle(zipPath, &mgr, &derr));
        QFile zf(zipPath);
        CHECK(zf.open(QIODevice::ReadOnly));
        const QByteArray zbytes = zf.readAll();
        CHECK(zbytes.contains("HostNotify"));
        CHECK(zbytes.contains("Notify"));
        CHECK(zbytes.contains("e2eaudit"));
        CHECK(zbytes.contains("manifest.json"));
        mgr.stop(QStringLiteral("e2eaudit"));
        waitUntil([&]() { return mgr.stateOf(QStringLiteral("e2eaudit")) == xpr::PluginState::Stopped; }, 3000);
        QCoreApplication::setOrganizationName(oldOrg);
        QCoreApplication::setApplicationName(oldApp);
    }

    std::printf("[e2e-proc] 通过 %d 项，失败 %d 项（真进程 HostCommandInvoke→HostCapabilityCall→HostCapabilityInvoke + 权限审计→诊断包）\n",
                g_e2e_pass, g_e2e_fail);
    return g_e2e_fail;
}
