// XPR 通道与进程层测试：NDJSON 分帧、JSON-RPC 配对/超时、受管进程退出语义。

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>

#include <cstdio>
#include <functional>

#include "xpr/Manifest.h"
#include "xpr/Kernel.h"
#include "xpr/PluginLog.h"
#include "xpr/ProcessHost.h"
#include "xpr/RpcChannel.h"

using namespace xpr;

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
// RpcChannel：分帧
// ---------------------------------------------------------------------------

static void testFrameSingleLine()
{
    RpcChannel ch;
    QString got;
    QObject::connect(&ch, &RpcChannel::notification,
                     [&](const QString &method, const QJsonObject &) { got = method; });

    ch.feed(QByteArray("{\"jsonrpc\":\"2.0\",\"method\":\"HostPing\"}\n"));
    CHECK_EQ(got, QStringLiteral("HostPing"));
}

static void testFrameAcrossChunks()
{
    RpcChannel ch;
    int count = 0;
    QObject::connect(&ch, &RpcChannel::notification,
                     [&](const QString &, const QJsonObject &) { ++count; });

    ch.feed(QByteArray("{\"jsonrpc\":\"2.0\",\"met"));
    CHECK_EQ(count, 0);
    ch.feed(QByteArray("hod\":\"HostPing\"}\n"));
    CHECK_EQ(count, 1);
}

static void testFrameCrlfAndBlank()
{
    RpcChannel ch;
    int count = 0;
    QObject::connect(&ch, &RpcChannel::notification,
                     [&](const QString &, const QJsonObject &) { ++count; });

    ch.feed(QByteArray("{\"method\":\"a\"}\r\n\r\n{\"method\":\"b\"}\n"));
    CHECK_EQ(count, 2);
}

static void testNonJsonGoesToLog()
{
    RpcChannel ch;
    QString captured;
    QObject::connect(&ch, &RpcChannel::nonJsonLine, [&](const QString &line) { captured = line; });

    ch.feed(QByteArray("plain text line\n"));
    CHECK_EQ(captured, QStringLiteral("plain text line"));
}

static void testRequestDetection()
{
    RpcChannel ch;
    QString method;
    QJsonValue id;
    QObject::connect(&ch, &RpcChannel::request,
                     [&](const QString &m, const QJsonValue &i, const QJsonObject &) {
                         method = m;
                         id = i;
                     });

    ch.feed(QByteArray("{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"HostPing\",\"params\":{}}\n"));
    CHECK_EQ(method, QStringLiteral("HostPing"));
    CHECK_EQ(id.toInt(), 7);
}

static void testResponsePairing()
{
    RpcChannel ch;
    int okId = -1;
    QObject::connect(&ch, &RpcChannel::callSucceeded,
                     [&](int callId, const QJsonValue &) { okId = callId; });

    const int callId = ch.call(QStringLiteral("HostPing"), {}, 5000);
    CHECK_EQ(ch.pendingCount(), 1);

    ch.feed(QByteArray("{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{}}\n"));
    CHECK_EQ(okId, callId);
    CHECK_EQ(ch.pendingCount(), 0);
}

static void testResponseError()
{
    RpcChannel ch;
    int code = 0;
    QObject::connect(&ch, &RpcChannel::callFailed,
                     [&](int, int c, const QString &) { code = c; });

    ch.call(QStringLiteral("ChatHistory"), {}, 5000);
    ch.feed(QByteArray("{\"jsonrpc\":\"2.0\",\"id\":1,\"error\":{\"code\":-32003,\"message\":\"no\"}}\n"));
    CHECK_EQ(code, -32003);
}

static void testCallTimeout()
{
    RpcChannel ch;
    int code = 0;
    QObject::connect(&ch, &RpcChannel::callFailed,
                     [&](int, int c, const QString &) { code = c; });

    ch.call(QStringLiteral("HostPing"), {}, 30);

    QEventLoop loop;
    QObject::connect(&ch, &RpcChannel::callFailed, &loop, [&] { loop.quit(); });
    QTimer::singleShot(500, &loop, &QEventLoop::quit);
    loop.exec();

    CHECK_EQ(code, -32001); // errors::kTimeout
    CHECK_EQ(ch.pendingCount(), 0);
}

static void testOversizeLine()
{
    RpcChannel ch;
    bool sawProtocolError = false;
    QObject::connect(&ch, &RpcChannel::protocolError,
                     [&](const QString &) { sawProtocolError = true; });

    ch.feed(QByteArray("x").repeated(RpcChannel::kMaxLineBytes + 10) + "\n");
    CHECK(sawProtocolError);
}

// ---------------------------------------------------------------------------
// PluginLog：环形缓冲
// ---------------------------------------------------------------------------

static void testLogRing()
{
    PluginLog log(3);
    for (int i = 0; i < 5; ++i) {
        log.append(QStringLiteral("p"), QStringLiteral("line %1").arg(i));
    }
    const QStringList lines = log.lines(QStringLiteral("p"));
    CHECK_EQ(lines.size(), 3);
    CHECK_EQ(lines.first(), QStringLiteral("line 2"));
    CHECK_EQ(lines.last(), QStringLiteral("line 4"));
}

// ---------------------------------------------------------------------------
// ProcessHost：受管进程的退出语义
// ---------------------------------------------------------------------------

static Manifest makeCmdManifest(const QStringList &args, int restartAttempts = 0)
{
    Manifest m;
    m.id = QStringLiteral("cmdtest");
    m.name = QStringLiteral("cmd");
    m.version = QStringLiteral("1.0.0");
    m.valid = true;
    m.runtimeType = RuntimeType::Process;
    m.stdio = StdioMode::Inherit;
    m.dir = QStringLiteral("C:/Windows/System32");
    m.entry = QStringLiteral("cmd.exe");
    m.args = args;
    m.readyTimeoutMs = 200;
    m.restartMaxAttempts = restartAttempts;
    return m;
}

/** 启动并等到终态；返回最终状态 */
static PluginState runToFinal(ProcessHost &host, int waitMs = 5000)
{
    QEventLoop loop;
    QObject::connect(&host, &ProcessHost::stateChanged, &loop,
                     [&](PluginState s, const QString &) {
                         if (s == PluginState::Stopped || s == PluginState::Crashed
                             || s == PluginState::Failed) {
                             loop.quit();
                         }
                     });
    QTimer::singleShot(waitMs, &loop, &QEventLoop::quit);
    loop.exec();
    return host.state();
}

/**
 * 探测当前环境能否创建子进程管道。
 *
 * 某些受限环境（沙箱 / 作业对象）里 QProcess 的 _pipe 会失败并给出
 * 「pipe: 操作已成功完成」这种 errno=0 的假错误。此时进程用例无法验证，
 * 应当明确跳过，而不是伪装成代码失败。
 */
static bool canSpawnProcess()
{
    static bool probed = false;
    static bool supported = false;
    if (probed) return supported;
    probed = true;

    QProcess probe;
    probe.setProgram(QStringLiteral("C:/Windows/System32/cmd.exe"));
    probe.setArguments({QStringLiteral("/c"), QStringLiteral("exit 0")});
    probe.start();
    supported = probe.waitForStarted(2000);
    if (supported) probe.waitForFinished(2000);
    return supported;
}

static void testProcessCleanExit()
{
    if (!canSpawnProcess()) return;
    if (!QFileInfo::exists(QStringLiteral("C:/Windows/System32/cmd.exe"))) {
        std::printf("[rpc] 跳过进程测试（没有 cmd.exe）\n");
        return;
    }

    PluginLog log;
    ProcessHost host(makeCmdManifest({QStringLiteral("/c"), QStringLiteral("exit 0")}), &log);

    QString err;
    const bool ok = host.start(&err);
    if (!ok) std::fprintf(stderr, "  start error: %s\n", qPrintable(err));
    CHECK(ok);
    CHECK_EQ(runToFinal(host), PluginState::Stopped);

    const QStringList lines = log.lines(QStringLiteral("cmdtest"));
    CHECK(!lines.isEmpty());
}

static void testProcessNonZeroExitIsCrash()
{
    if (!canSpawnProcess()) return;
    if (!QFileInfo::exists(QStringLiteral("C:/Windows/System32/cmd.exe"))) return;

    PluginLog log;
    // restartMaxAttempts=0：不自动重启，避免测试等待
    ProcessHost host(makeCmdManifest({QStringLiteral("/c"), QStringLiteral("exit 3")}, 0), &log);

    QString err;
    CHECK(host.start(&err));
    CHECK_EQ(runToFinal(host), PluginState::Crashed);
}

static void testProcessKillNow()
{
    if (!canSpawnProcess()) return;
    if (!QFileInfo::exists(QStringLiteral("C:/Windows/System32/cmd.exe"))) return;

    PluginLog log;
    // ping 本机若干次，保证进程存活足够久
    ProcessHost host(makeCmdManifest({QStringLiteral("/c"),
                                      QStringLiteral("ping -n 20 127.0.0.1 > nul")}, 0), &log);

    QString err;
    CHECK(host.start(&err));
    CHECK(host.isRunning());
    CHECK(host.pid() > 0);

    host.killNow();
    CHECK(!host.isRunning());
}

/** 打印进程创建能力诊断（不计入通过/失败） */
static void printSpawnDiagnostics()
{
    QProcess probe;
    probe.setProgram(QStringLiteral("C:/Windows/System32/cmd.exe"));
    probe.setArguments({QStringLiteral("/c"), QStringLiteral("exit 0")});
    probe.start();
    const bool piped = probe.waitForStarted(1500);
    if (piped) probe.waitForFinished(1000);

    const bool detached = QProcess::startDetached(QStringLiteral("C:/Windows/System32/cmd.exe"),
                                                  {QStringLiteral("/c"), QStringLiteral("exit 0")});
    std::printf("[rpc] 进程诊断：QProcess(管道)=%s, startDetached=%s\n",
                piped ? "ok" : "fail", detached ? "ok" : "fail");
}

// ---------------------------------------------------------------------------
// 端到端：真实示例插件（Node）跑完整协议闭环
// ---------------------------------------------------------------------------

/**
 * 定位测试资源：环境变量优先 → 仓内正式位置（拆仓前）→ 客户端测试夹具（拆仓后自包含）。
 * 夹具副本由 scripts/check-fixtures.mjs 与正式文件比对，防止漂移。
 */
static QString resolveTestAsset(const char *envName, const QString &repoRelative,
                                const QString &fixtureRelative)
{
    if (const QByteArray env = qgetenv(envName); !env.isEmpty()) {
        const QString p = QString::fromLocal8Bit(env);
        if (QFileInfo::exists(p)) return p;
    }
    const QDir bin(QCoreApplication::applicationDirPath());
    const QString repo = bin.absoluteFilePath(QStringLiteral("../../../") + repoRelative);
    if (QFileInfo::exists(repo)) return repo;
    const QString fixture =
        bin.absoluteFilePath(QStringLiteral("../../../client/tests/fixtures/") + fixtureRelative);
    if (QFileInfo::exists(fixture)) return fixture;
    return QString();
}

static void testPingpongEndToEnd()
{
    const QString script = resolveTestAsset("TYCHAT_PINGPONG_PLUGIN",
                                            QStringLiteral("examples/ExPlugin/PingPong/main.cjs"),
                                            QStringLiteral("pingpong/main.cjs"));
    if (script.isEmpty()) {
        std::printf("[rpc] 跳过端到端测试（找不到示例插件或夹具）\n");
        return;
    }

    QProcess proc;
    proc.setProgram(QStringLiteral("node"));
    proc.setArguments({script});
    proc.start();
    if (!proc.waitForStarted(3000)) {
        std::printf("[rpc] 跳过端到端测试（node 不可用）\n");
        return;
    }

    QByteArray buffer;
    QStringList lines;

    auto pump = [&] {
        buffer += proc.readAllStandardOutput();
        int nl = -1;
        while ((nl = buffer.indexOf('\n')) >= 0) {
            const QString line = QString::fromUtf8(buffer.left(nl)).trimmed();
            buffer.remove(0, nl + 1);
            if (!line.isEmpty()) lines.append(line);
        }
    };

    auto waitFor = [&](const std::function<bool()> &pred, int timeoutMs) -> bool {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < timeoutMs) {
            pump();
            if (pred()) return true;
            proc.waitForReadyRead(20);
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        }
        return false;
    };

    // 1. 插件启动后应主动发 PluginHello
    const bool gotHello = waitFor([&] {
        for (const QString &l : lines) {
            if (l.contains(QStringLiteral("PluginHello"))) return true;
        }
        return false;
    }, 4000);
    CHECK(gotHello);

    // 2. 内核回 HostWelcome
    proc.write("{\"jsonrpc\":\"2.0\",\"method\":\"HostWelcome\","
               "\"params\":{\"apiVersion\":1}}\n");

    // 3. 推一条 !ping 入站事件
    QJsonObject message;
    message.insert(QStringLiteral("id"), QStringLiteral("m1"));
    message.insert(QStringLiteral("conversationId"), QStringLiteral("#general"));
    message.insert(QStringLiteral("senderId"), QStringLiteral("u_1"));
    message.insert(QStringLiteral("senderName"), QStringLiteral("张三"));
    message.insert(QStringLiteral("text"), QStringLiteral("!ping"));

    QJsonObject payload;
    payload.insert(QStringLiteral("message"), message);

    QJsonObject params;
    params.insert(QStringLiteral("topic"), QStringLiteral("ChatMessageInbound"));
    params.insert(QStringLiteral("payload"), payload);

    QJsonObject event;
    event.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
    event.insert(QStringLiteral("method"), QStringLiteral("HostEvent"));
    event.insert(QStringLiteral("params"), params);

    proc.write(QJsonDocument(event).toJson(QJsonDocument::Compact));
    proc.write("\n");

    // 4. 插件应调用 ChatSendAsUser 回 pong
    const bool gotSend = waitFor([&] {
        for (const QString &l : lines) {
            if (l.contains(QStringLiteral("ChatSendAsUser"))) return true;
        }
        return false;
    }, 4000);
    CHECK(gotSend);

    bool foundPong = false;
    for (const QString &l : lines) {
        if (!l.contains(QStringLiteral("ChatSendAsUser"))) continue;
        const QJsonObject req = QJsonDocument::fromJson(l.toUtf8()).object();
        const QJsonObject p = req.value(QStringLiteral("params")).toObject();
        if (p.value(QStringLiteral("text")).toString() == QStringLiteral("pong")
            && p.value(QStringLiteral("conversationId")).toString() == QStringLiteral("#general")) {
            foundPong = true;
        }
    }
    CHECK(foundPong);

    proc.kill();
    proc.waitForFinished(2000);
}

/**
 * 端到端：内核 ↔ SDK 插件。
 *
 * 生成一个使用 sdk/node/xpr.cjs 的临时插件脚本，验证 SDK 与真实内核通道互通
 * （对照 testPingpongEndToEnd：那条走的是裸协议）。
 */
static void testSdkPluginEndToEnd()
{
    const QString sdkPath = resolveTestAsset("TYCHAT_SDK_XPR",
                                             QStringLiteral("sdk/node/xpr.cjs"),
                                             QStringLiteral("sdk/xpr.cjs"));
    if (sdkPath.isEmpty()) {
        std::printf("[rpc] 跳过 SDK 端到端（找不到 sdk/node/xpr.cjs 或夹具）\n");
        return;
    }

    const QString tmpDir = QDir(QCoreApplication::applicationDirPath())
                               .absoluteFilePath(QStringLiteral("../../tmp"));
    QDir().mkpath(tmpDir);
    const QString scriptPath = QDir(tmpDir).absoluteFilePath(QStringLiteral("sdk-plugin-test.cjs"));

    const QString script =
        QStringLiteral(
            "const { connect } = require('%1');\n"
            "const host = connect();\n"
            "host.on('ChatMessageInbound', (payload) => {\n"
            "  const m = payload.message;\n"
            "  if (!m || m.text !== '!ping') return;\n"
            "  host.chat.send(m.conversationId, 'sdk-pong').catch(() => {});\n"
            "});\n")
            .arg(QDir::fromNativeSeparators(sdkPath));

    QFile f(scriptPath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        std::printf("[rpc] 跳过 SDK 端到端（脚本写入失败）\n");
        return;
    }
    f.write(script.toUtf8());
    f.close();

    QProcess proc;
    proc.setProgram(QStringLiteral("node"));
    proc.setArguments({scriptPath});
    proc.start();
    if (!proc.waitForStarted(3000)) {
        std::printf("[rpc] 跳过 SDK 端到端（node 不可用）\n");
        return;
    }

    QByteArray buffer;
    QStringList lines;

    auto pump = [&] {
        buffer += proc.readAllStandardOutput();
        int nl = -1;
        while ((nl = buffer.indexOf('\n')) >= 0) {
            const QString line = QString::fromUtf8(buffer.left(nl)).trimmed();
            buffer.remove(0, nl + 1);
            if (!line.isEmpty()) lines.append(line);
        }
    };

    auto waitFor = [&](const std::function<bool()> &pred, int timeoutMs) -> bool {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < timeoutMs) {
            pump();
            if (pred()) return true;
            proc.waitForReadyRead(20);
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        }
        return false;
    };

    // SDK 启动即发 PluginHello
    CHECK(waitFor([&] {
        for (const QString &l : lines) {
            if (l.contains(QStringLiteral("PluginHello"))) return true;
        }
        return false;
    }, 4000));

    // 内核回 welcome
    proc.write("{\"jsonrpc\":\"2.0\",\"method\":\"HostWelcome\","
               "\"params\":{\"apiVersion\":1,\"pluginId\":\"sdktest\"}}\n");

    // 推一条事件
    QJsonObject message;
    message.insert(QStringLiteral("id"), QStringLiteral("m1"));
    message.insert(QStringLiteral("conversationId"), QStringLiteral("#general"));
    message.insert(QStringLiteral("text"), QStringLiteral("!ping"));

    QJsonObject payload;
    payload.insert(QStringLiteral("message"), message);

    QJsonObject params;
    params.insert(QStringLiteral("topic"), QStringLiteral("ChatMessageInbound"));
    params.insert(QStringLiteral("payload"), payload);

    QJsonObject event;
    event.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
    event.insert(QStringLiteral("method"), QStringLiteral("HostEvent"));
    event.insert(QStringLiteral("params"), params);

    proc.write(QJsonDocument(event).toJson(QJsonDocument::Compact));
    proc.write("\n");

    // SDK 应通过 chat.send 回 sdk-pong
    CHECK(waitFor([&] {
        for (const QString &l : lines) {
            if (l.contains(QStringLiteral("ChatSendAsUser"))) return true;
        }
        return false;
    }, 4000));

    bool found = false;
    for (const QString &l : lines) {
        if (!l.contains(QStringLiteral("ChatSendAsUser"))) continue;
        const QJsonObject req = QJsonDocument::fromJson(l.toUtf8()).object();
        const QJsonObject p = req.value(QStringLiteral("params")).toObject();
        if (p.value(QStringLiteral("text")).toString() == QStringLiteral("sdk-pong")) found = true;
    }
    CHECK(found);

    proc.kill();
    proc.waitForFinished(2000);
    QFile::remove(scriptPath);
}

/**
 * 端到端：HostPipelineInvoke 往返。
 *
 * 用 SDK 写一个只做 outbound 改写的插件，验证
 *   内核 → 插件（HostPipelineInvoke）→ 回包（action/message）
 * 这条链路在真实进程上成立。
 */
static void testPipelineInvokeEndToEnd()
{
    const QString sdkPath = resolveTestAsset("TYCHAT_SDK_XPR",
                                             QStringLiteral("sdk/node/xpr.cjs"),
                                             QStringLiteral("sdk/xpr.cjs"));
    if (sdkPath.isEmpty()) {
        std::printf("[rpc] 跳过管道端到端（找不到 SDK 或夹具）\n");
        return;
    }

    const QString tmpDir = QDir(QCoreApplication::applicationDirPath())
                               .absoluteFilePath(QStringLiteral("../../tmp"));
    QDir().mkpath(tmpDir);
    const QString scriptPath = QDir(tmpDir).absoluteFilePath(QStringLiteral("pipeline-test.cjs"));

    const QString script =
        QStringLiteral(
            "const { connect } = require('%1');\n"
            "const host = connect();\n"
            "host.onPipeline('Outbound', (message) => ({\n"
            "  action: 'replace',\n"
            "  message: { ...message, text: message.text + ' [signed]' },\n"
            "}));\n")
            .arg(QDir::fromNativeSeparators(sdkPath));

    QFile f(scriptPath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        std::printf("[rpc] 跳过管道端到端（脚本写入失败）\n");
        return;
    }
    f.write(script.toUtf8());
    f.close();

    QProcess proc;
    proc.setProgram(QStringLiteral("node"));
    proc.setArguments({scriptPath});
    proc.start();
    if (!proc.waitForStarted(3000)) {
        std::printf("[rpc] 跳过管道端到端（node 不可用）\n");
        return;
    }

    // 用 RpcChannel 直接驱动这条通道
    RpcChannel channel;
    QObject::connect(&channel, &RpcChannel::sendLine, [&proc](const QByteArray &line) {
        proc.write(line);
        proc.write("\n");
    });

    QJsonValue pipelineResult;
    int callCode = -999;
    QObject::connect(&channel, &RpcChannel::callSucceeded,
                     [&pipelineResult](int, const QJsonValue &result) {
                         pipelineResult = result;
                     });
    QObject::connect(&channel, &RpcChannel::callFailed,
                     [&callCode](int, int code, const QString &) { callCode = code; });

    bool welcomed = false;
    QByteArray buffer;
    QObject::connect(&proc, &QProcess::readyReadStandardOutput, [&] {
        buffer += proc.readAllStandardOutput();
        int nl = -1;
        while ((nl = buffer.indexOf('\n')) >= 0) {
            const QByteArray line = buffer.left(nl);
            buffer.remove(0, nl + 1);

            // 逐行判定：hello 那行随后会被 channel 消费，不能事后在 buffer 里找
            if (!welcomed && line.contains("PluginHello")) {
                proc.write("{\"jsonrpc\":\"2.0\",\"method\":\"HostWelcome\","
                           "\"params\":{\"apiVersion\":1,\"pluginId\":\"pipetest\"}}\n");
                welcomed = true;
            }
            channel.feed(line + "\n");
        }
    });

    // 等 hello 后回 welcome
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 4000 && !welcomed) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        proc.waitForReadyRead(20);
    }
    CHECK(welcomed);

    QJsonObject message;
    message.insert(QStringLiteral("text"), QStringLiteral("hello"));

    QJsonObject params;
    params.insert(QStringLiteral("stage"), QStringLiteral("Outbound"));
    params.insert(QStringLiteral("message"), message);

    channel.call(QString::fromLatin1(methods::kHostPipelineInvoke), params, 2000);

    timer.restart();
    while (timer.elapsed() < 4000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        proc.waitForReadyRead(20);
        if (callCode != -999 || !pipelineResult.isNull()) break;
    }

    CHECK(callCode == -999); // 没有失败
    CHECK(!pipelineResult.isNull());
    CHECK_EQ(pipelineResult.toObject().value(QStringLiteral("action")).toString(),
             QStringLiteral("replace"));
    CHECK_EQ(pipelineResult.toObject()
                 .value(QStringLiteral("message"))
                 .toObject()
                 .value(QStringLiteral("text"))
                 .toString(),
             QStringLiteral("hello [signed]"));

    proc.kill();
    proc.waitForFinished(2000);
    QFile::remove(scriptPath);
}

/**
 * 端到端崩溃链路：启动 → 崩溃 → 退避重启 → 连续崩溃 → 熔断 → Failed。
 *
 * 用复制来的 cmd.exe 冒充"自杀插件"（exit 1），避免依赖 node：
 * entry 必须位于插件目录内（ManifestValidator 的路径校验），所以复制一份。
 */
static void testCrashLoopCircuitBreaker()
{
    if (!canSpawnProcess()) return;

    const QString cmdSrc = QStringLiteral("C:/Windows/System32/cmd.exe");
    if (!QFileInfo::exists(cmdSrc)) {
        std::printf("[rpc] 跳过崩溃链路测试（没有 cmd.exe）\n");
        return;
    }

    const QString base = QDir(QCoreApplication::applicationDirPath())
                             .absoluteFilePath(QStringLiteral("../../tmp/crash-test"));
    QDir(base).removeRecursively();

    const QString pluginDir = base + QStringLiteral("/ExPlugin/crasher");
    QDir().mkpath(pluginDir);

    if (!QFile::copy(cmdSrc, pluginDir + QStringLiteral("/cmd.exe"))) {
        std::printf("[rpc] 跳过崩溃链路测试（复制 cmd.exe 失败）\n");
        return;
    }

    QJsonObject runtime;
    runtime.insert(QStringLiteral("type"), QStringLiteral("process"));
    runtime.insert(QStringLiteral("entry"), QStringLiteral("cmd.exe"));
    runtime.insert(QStringLiteral("args"), QJsonArray{QStringLiteral("/c"), QStringLiteral("exit 1")});
    runtime.insert(QStringLiteral("stdio"), QStringLiteral("rpc"));
    runtime.insert(QStringLiteral("readyTimeoutMs"), 3000);

    QJsonObject restart;
    restart.insert(QStringLiteral("maxAttempts"), 2); // 崩溃 3 次后熔断
    restart.insert(QStringLiteral("windowMs"), 60000);
    runtime.insert(QStringLiteral("restart"), restart);

    QJsonObject manifest;
    manifest.insert(QStringLiteral("apiVersion"), 1);
    manifest.insert(QStringLiteral("id"), QStringLiteral("crasher"));
    manifest.insert(QStringLiteral("name"), QStringLiteral("崩溃测试"));
    manifest.insert(QStringLiteral("version"), QStringLiteral("1.0.0"));
    manifest.insert(QStringLiteral("runtime"), runtime);

    QFile mf(pluginDir + QStringLiteral("/plugin.json"));
    if (!mf.open(QIODevice::WriteOnly)) {
        std::printf("[rpc] 跳过崩溃链路测试（写清单失败）\n");
        return;
    }
    mf.write(QJsonDocument(manifest).toJson());
    mf.close();

    xpr::Kernel kernel;
    CHECK_EQ(kernel.scan(base), 1);

    int crashes = 0;
    QObject::connect(&kernel, &xpr::Kernel::pluginStateChanged,
                     [&](const QString &id, xpr::PluginState state, const QString &) {
                         if (id != QStringLiteral("crasher")) return;
                         if (state == xpr::PluginState::Crashed) ++crashes;
                     });

    QString err;
    CHECK(kernel.start(QStringLiteral("crasher"), &err));

    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 20000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        if (kernel.stateOf(QStringLiteral("crasher")) == xpr::PluginState::Failed) break;
    }

    CHECK(kernel.stateOf(QStringLiteral("crasher")) == xpr::PluginState::Failed);
    CHECK(crashes >= 3); // 重启两次后再崩一次才熔断

    bool sawBreaker = false;
    for (const QString &line : kernel.logLines(QStringLiteral("crasher"))) {
        if (line.contains(QStringLiteral("熔断"))) sawBreaker = true;
    }
    CHECK(sawBreaker);

    QDir(base).removeRecursively();
}

static bool waitForState(ProcessHost &host, PluginState wanted, int timeoutMs)
{
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < timeoutMs) {
        if (host.state() == wanted) return true;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(10);
    }
    return host.state() == wanted;
}

/** 评审复现：启动后握手完成前点「停止」，不得被超时改写成 Crashed 并自动重启 */
static void testStopBeforeReadyNoRestart()
{
    if (!canSpawnProcess()) return;
    if (!QFileInfo::exists(QStringLiteral("C:/Windows/System32/cmd.exe"))) return;

    PluginLog log;
    Manifest m = makeCmdManifest({QStringLiteral("/c"), QStringLiteral("ping -n 20 127.0.0.1 > nul")}, 2);
    m.stdio = StdioMode::Rpc;
    m.readyTimeoutMs = 200;

    ProcessHost host(m, &log);
    bool sawCrashed = false;
    QObject::connect(&host, &ProcessHost::stateChanged, [&](PluginState s, const QString &) {
        if (s == PluginState::Crashed) sawCrashed = true;
    });

    QString err;
    CHECK(host.start(&err));
    host.stop(); // 握手还没发生就点停止

    PluginState finalState = PluginState::Armed;
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < 8000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        const PluginState s = host.state();
        if (s == PluginState::Stopped || s == PluginState::Failed
            || s == PluginState::Crashed) {
            finalState = s;
            break;
        }
    }

    CHECK_EQ(finalState, PluginState::Stopped);
    CHECK(!sawCrashed);

    bool restarted = false;
    for (const QString &line : log.lines(QStringLiteral("cmdtest"))) {
        if (line.contains(QStringLiteral("自动重启"))) restarted = true;
    }
    CHECK(!restarted);
}

/** 评审复现：RPC 握手超时 → 终态 Failed，不得被改写成 Crashed 或进入自动重启 */
static void testHandshakeTimeoutStaysFailed()
{
    if (!canSpawnProcess()) return;
    if (!QFileInfo::exists(QStringLiteral("C:/Windows/System32/cmd.exe"))) return;

    PluginLog log;
    Manifest m = makeCmdManifest({QStringLiteral("/c"), QStringLiteral("ping -n 20 127.0.0.1 > nul")}, 2);
    m.stdio = StdioMode::Rpc;
    m.readyTimeoutMs = 150;

    ProcessHost host(m, &log);
    int crashedCount = 0;
    QObject::connect(&host, &ProcessHost::stateChanged, [&](PluginState s, const QString &) {
        if (s == PluginState::Crashed) ++crashedCount;
    });

    QString err;
    CHECK(host.start(&err));
    CHECK(waitForState(host, PluginState::Failed, 3000));

    QElapsedTimer t;
    t.start();
    while (t.elapsed() < 700) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(10);
    }

    CHECK_EQ(host.state(), PluginState::Failed);
    CHECK_EQ(crashedCount, 0);

    bool restarted = false;
    for (const QString &line : log.lines(QStringLiteral("cmdtest"))) {
        if (line.contains(QStringLiteral("自动重启"))) restarted = true;
    }
    CHECK(!restarted);
}

/** HostPing 连续无响应达到阈值后：失联 → Crashed（并进入重启/熔断流程） */
static void testUnresponsiveGoesToCrashed()
{
    if (!canSpawnProcess()) return;
    if (!QFileInfo::exists(QStringLiteral("C:/Windows/System32/cmd.exe"))) return;

    PluginLog log;
    Manifest m = makeCmdManifest({QStringLiteral("/c"), QStringLiteral("ping -n 20 127.0.0.1 > nul")}, 0);
    ProcessHost host(m, &log);

    QString err;
    CHECK(host.start(&err));
    CHECK(host.isRunning());

    host.terminateUnresponsive();
    CHECK(waitForState(host, PluginState::Crashed, 2000));
    CHECK_EQ(host.state(), PluginState::Crashed);

    bool sawLost = false;
    for (const QString &line : log.lines(QStringLiteral("cmdtest"))) {
        if (line.contains(QStringLiteral("失联"))) sawLost = true;
    }
    CHECK(sawLost);
}

/**
 * 握手校验：
 *   1) 文档/示例写法（带 id 的请求 PluginHello）也能完成握手，重复 hello 被忽略
 *   2) apiVersion 不兼容的握手被拒绝 → Failed
 */
static void testHelloRequestHandshake()
{
    if (!canSpawnProcess()) return;

    const QString nodeExe = QStandardPaths::findExecutable(QStringLiteral("node"));
    if (nodeExe.isEmpty()) {
        std::printf("[rpc] 跳过 hello 请求握手测试（node 不可用）\n");
        return;
    }

    const QString tmpDir = QDir(QCoreApplication::applicationDirPath())
                               .absoluteFilePath(QStringLiteral("../../tmp"));
    QDir().mkpath(tmpDir);
    const QString scriptPath = QDir(tmpDir).absoluteFilePath(QStringLiteral("xpr-hello-test.cjs"));
    QFile f(scriptPath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;
    f.write(R"JS(
const apiVersion = Number(process.argv[2] || 1);
const send = (o) => process.stdout.write(JSON.stringify(o) + '\n');
// 握手的文档/示例写法：带 id 的请求
send({ jsonrpc: '2.0', id: 'hello', method: 'PluginHello', params: { apiVersion, pluginVersion: '1.0.0' } });
// 重复握手应被忽略
setTimeout(() => send({ jsonrpc: '2.0', id: 'hello2', method: 'PluginHello', params: { apiVersion: 1 } }), 80);
setTimeout(() => process.exit(0), 350);
)JS");
    f.close();

    const QFileInfo nodeInfo(nodeExe);
    auto makeHelloManifest = [&](const QString &id, const QString &apiVersion) {
        Manifest m;
        m.id = id;
        m.name = id;
        m.version = QStringLiteral("1.0.0");
        m.valid = true;
        m.runtimeType = RuntimeType::Process;
        m.stdio = StdioMode::Rpc;
        m.dir = nodeInfo.absolutePath();
        m.entry = nodeInfo.fileName();
        m.args = { scriptPath, apiVersion };
        m.readyTimeoutMs = 1500;
        m.restartMaxAttempts = 0;
        return m;
    };

    {
        PluginLog log;
        ProcessHost host(makeHelloManifest(QStringLiteral("hellotest"), QStringLiteral("1")), &log);
        int readyCount = 0;
        QObject::connect(&host, &ProcessHost::stateChanged, [&](PluginState s, const QString &) {
            if (s == PluginState::Ready) ++readyCount;
        });

        QString err;
        CHECK(host.start(&err));
        CHECK(waitForState(host, PluginState::Ready, 3000));
        CHECK_EQ(readyCount, 1);
        CHECK(waitForState(host, PluginState::Stopped, 3000));
        CHECK_EQ(readyCount, 1); // 重复 hello 没有再次触发 Ready
    }

    {
        PluginLog log;
        ProcessHost host(makeHelloManifest(QStringLiteral("hellobad"), QStringLiteral("2")), &log);
        QString err;
        CHECK(host.start(&err));
        CHECK(waitForState(host, PluginState::Failed, 3000));
        CHECK_EQ(host.state(), PluginState::Failed);
    }
}

int runRpcTests()
{
    printSpawnDiagnostics();

    testFrameSingleLine();
    testFrameAcrossChunks();
    testFrameCrlfAndBlank();
    testNonJsonGoesToLog();
    testRequestDetection();
    testResponsePairing();
    testResponseError();
    testCallTimeout();
    testOversizeLine();

    testLogRing();

    if (!canSpawnProcess()) {
        std::printf("[rpc] 提示：当前环境无法创建子进程管道，已跳过 3 个进程用例"
                    "（请在桌面环境复跑本程序验证）\n");
    }
    testProcessCleanExit();
    testProcessNonZeroExitIsCrash();
    testProcessKillNow();
    testStopBeforeReadyNoRestart();
    testHandshakeTimeoutStaysFailed();
    testUnresponsiveGoesToCrashed();
    testHelloRequestHandshake();
    testPingpongEndToEnd();
    testSdkPluginEndToEnd();
    testPipelineInvokeEndToEnd();
    testCrashLoopCircuitBreaker();

    std::printf("[rpc] 通过 %d 项，失败 %d 项\n", g_pass, g_fail);
    return g_fail;
}
