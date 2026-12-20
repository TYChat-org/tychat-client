// M4 测试：消息管道语义（pass/drop/replace/超时）与权限模式（advisory/strict）。

#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>

#include <cstdio>

#include "plugin-api.h"
#include "xpr/HostCallbacks.h"
#include "xpr/Manifest.h"
#include "xpr/Pipeline.h"
#include "xpr/RpcChannel.h"
#include "xpr/RpcDispatcher.h"
#include "xpr/TrustStore.h"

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
// Pipeline
// ---------------------------------------------------------------------------

static QJsonObject actionObject(const char *action, const QJsonObject &message = QJsonObject())
{
    QJsonObject o;
    o.insert(QStringLiteral("action"), QString::fromLatin1(action));
    if (!message.isEmpty()) o.insert(QStringLiteral("message"), message);
    return o;
}

static void testPipelineWithoutParticipants()
{
    Pipeline pipeline;
    pipeline.setParticipantProvider([](Pipeline::Stage) { return QStringList(); });
    pipeline.setInvoker([](const QString &, Pipeline::Stage, const QJsonObject &,
                           std::function<void(const QJsonObject &)>) {});

    bool called = false;
    Pipeline::Result got;
    pipeline.run(Pipeline::Stage::Outbound, QJsonObject(), 50,
                 [&](const Pipeline::Result &r) {
                     called = true;
                     got = r;
                 });

    CHECK(called);
    CHECK(got.action == Pipeline::Action::Pass);
    CHECK(!got.timedOut);
}

static void testPipelineAllPass()
{
    Pipeline pipeline;
    QStringList visited;

    pipeline.setParticipantProvider([](Pipeline::Stage) {
        return QStringList{QStringLiteral("a"), QStringLiteral("b")};
    });
    pipeline.setInvoker([&visited](const QString &id, Pipeline::Stage, const QJsonObject &,
                                   std::function<void(const QJsonObject &)> callback) {
        visited.append(id);
        callback(actionObject("pass"));
    });

    Pipeline::Result got;
    pipeline.run(Pipeline::Stage::Outbound, QJsonObject(), 50, [&](const Pipeline::Result &r) {
        got = r;
    });

    CHECK_EQ(visited, (QStringList{QStringLiteral("a"), QStringLiteral("b")}));
    CHECK(got.action == Pipeline::Action::Pass);
}

static void testPipelineDropStopsChain()
{
    Pipeline pipeline;
    QStringList visited;

    pipeline.setParticipantProvider([](Pipeline::Stage) {
        return QStringList{QStringLiteral("blocker"), QStringLiteral("never")};
    });
    pipeline.setInvoker([&visited](const QString &id, Pipeline::Stage, const QJsonObject &,
                                   std::function<void(const QJsonObject &)> callback) {
        visited.append(id);
        callback(actionObject(id == QStringLiteral("blocker") ? "drop" : "pass"));
    });

    Pipeline::Result got;
    pipeline.run(Pipeline::Stage::Outbound, QJsonObject(), 50, [&](const Pipeline::Result &r) {
        got = r;
    });

    CHECK_EQ(visited.size(), 1);
    CHECK(got.action == Pipeline::Action::Drop);
    CHECK_EQ(got.decidedBy, QStringLiteral("blocker"));
}

static void testPipelineReplacePropagates()
{
    Pipeline pipeline;
    QJsonObject seenBySecond;

    QJsonObject original;
    original.insert(QStringLiteral("text"), QStringLiteral("hi"));

    pipeline.setParticipantProvider([](Pipeline::Stage) {
        return QStringList{QStringLiteral("decorator"), QStringLiteral("observer")};
    });
    pipeline.setInvoker([&seenBySecond](const QString &id, Pipeline::Stage,
                                        const QJsonObject &message,
                                        std::function<void(const QJsonObject &)> callback) {
        if (id == QStringLiteral("decorator")) {
            QJsonObject decorated;
            decorated.insert(QStringLiteral("text"),
                             message.value(QStringLiteral("text")).toString()
                                 + QStringLiteral(" [signed]"));
            callback(actionObject("replace", decorated));
            return;
        }
        seenBySecond = message;
        callback(actionObject("pass"));
    });

    Pipeline::Result got;
    pipeline.run(Pipeline::Stage::Outbound, original, 50, [&](const Pipeline::Result &r) {
        got = r;
    });

    // 第二个插件看到的是被改写后的消息
    CHECK_EQ(seenBySecond.value(QStringLiteral("text")).toString(),
             QStringLiteral("hi [signed]"));
    CHECK(got.action == Pipeline::Action::Replace);
    CHECK_EQ(got.message.value(QStringLiteral("text")).toString(),
             QStringLiteral("hi [signed]"));
}

static void testPipelineTimeoutPasses()
{
    Pipeline pipeline;
    pipeline.setParticipantProvider([](Pipeline::Stage) {
        return QStringList{QStringLiteral("slow")};
    });
    // 永不回调，模拟插件卡死
    pipeline.setInvoker([](const QString &, Pipeline::Stage, const QJsonObject &,
                           std::function<void(const QJsonObject &)>) {});

    bool called = false;
    Pipeline::Result got;

    QEventLoop loop;
    pipeline.run(Pipeline::Stage::Outbound, QJsonObject(), 40,
                 [&](const Pipeline::Result &r) {
                     called = true;
                     got = r;
                     loop.quit();
                 });
    QTimer::singleShot(1000, &loop, &QEventLoop::quit);
    loop.exec();

    CHECK(called);
    CHECK(got.timedOut);
    CHECK(got.action == Pipeline::Action::Pass); // 超时必须放行
}

static void testPipelineRejectsConcurrentRun()
{
    Pipeline pipeline;
    pipeline.setParticipantProvider([](Pipeline::Stage) {
        return QStringList{QStringLiteral("slow")};
    });
    // 永不回调：模拟插件卡死，让第一条请求一直占着执行位
    pipeline.setInvoker([](const QString &, Pipeline::Stage, const QJsonObject &,
                           std::function<void(const QJsonObject &)>) {});

    int firstCalls = 0;
    int secondCalls = 0;

    pipeline.run(Pipeline::Stage::Outbound, QJsonObject(), 500,
                 [&](const Pipeline::Result &) { ++firstCalls; });

    // 新语义：第二条进入有界 FIFO 队列（不再立刻按 pass 回调），等第一条结束后才处理
    pipeline.run(Pipeline::Stage::Outbound, QJsonObject(), 500,
                 [&](const Pipeline::Result &) { ++secondCalls; });

    CHECK_EQ(secondCalls, 0);
    CHECK_EQ(firstCalls, 0);
    CHECK_EQ(pipeline.pendingCount(), 1);

    // 队列满（上限 kMaxPending）：再多来的请求立即回 busy=true 明确拒绝
    for (int i = 0; i < Pipeline::kMaxPending; ++i) {
        pipeline.run(Pipeline::Stage::Outbound, QJsonObject(), 500,
                     [](const Pipeline::Result &) {});
    }
    CHECK_EQ(pipeline.pendingCount(), Pipeline::kMaxPending);

    int busyCalls = 0;
    bool busyFlag = false;
    pipeline.run(Pipeline::Stage::Outbound, QJsonObject(), 500,
                 [&](const Pipeline::Result &r) {
                     ++busyCalls;
                     busyFlag = r.busy;
                 });
    CHECK_EQ(busyCalls, 1);
    CHECK(busyFlag);
}

// ---------------------------------------------------------------------------
// 权限：声明 != 授权
// ---------------------------------------------------------------------------

static Manifest makeManifest(const QString &permissions, const QString &hash)
{
    Manifest m;
    m.id = QStringLiteral("p");
    m.name = m.id;
    m.version = QStringLiteral("1.0.0");
    m.valid = true;
    m.manifestHash = hash;
    for (const QString &p : permissions.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        m.permissions.append(p.trimmed());
    }
    return m;
}

static QJsonObject dispatchOnce(RpcDispatcher &dispatcher, RpcChannel &channel,
                                const Manifest &manifest, const QString &method,
                                const QJsonObject &params)
{
    QByteArray reply;
    const auto conn = QObject::connect(&channel, &RpcChannel::sendLine,
                                       [&reply](const QByteArray &line) { reply = line; });

    dispatcher.handle(manifest.id, method, QJsonValue(1), params, &channel, manifest);
    QObject::disconnect(conn);

    return QJsonDocument::fromJson(reply).object();
}

static HostCallbacks countingCallbacks(int *convCalls)
{
    HostCallbacks cb;
    cb.sendMessage = [](const QString &, const QString &, const QString &, const QJsonObject &, QString *) -> QString {
        return QString();
    };
    cb.conversations = [convCalls]() {
        if (convCalls) ++(*convCalls);
        return QJsonArray();
    };
    return cb;
}

static void testPermissionDeniedWhenUntrusted()
{
    int calls = 0;
    RpcDispatcher dispatcher;
    dispatcher.setCallbacks(countingCallbacks(&calls));

    MemoryTrustStore store; // 空：从未信任
    dispatcher.setTrustStore(&store);

    RpcChannel channel;
    const Manifest m = makeManifest(QStringLiteral("ChatRead"), QStringLiteral("h1"));

    const QJsonObject reply = dispatchOnce(dispatcher, channel, m,
                                           QString::fromLatin1(methods::kConvList), QJsonObject());

    CHECK_EQ(reply.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(),
             int(errors::kPermissionDenied));
    CHECK_EQ(calls, 0); // 拒绝发生在调用宿主之前
}

static void testPermissionDeniedWithoutTrustStore()
{
    int calls = 0;
    RpcDispatcher dispatcher; // 故意不注入 TrustStore
    dispatcher.setCallbacks(countingCallbacks(&calls));

    RpcChannel channel;
    const Manifest m = makeManifest(QStringLiteral("ChatRead"), QStringLiteral("h1"));

    const QJsonObject reply = dispatchOnce(dispatcher, channel, m,
                                           QString::fromLatin1(methods::kConvList), QJsonObject());

    CHECK_EQ(reply.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(),
             int(errors::kPermissionDenied));
    CHECK_EQ(calls, 0);
}

static void testPermissionGrantedAfterTrust()
{
    int calls = 0;
    RpcDispatcher dispatcher;
    dispatcher.setCallbacks(countingCallbacks(&calls));

    MemoryTrustStore store;
    const Manifest m = makeManifest(QStringLiteral("ChatRead"), QStringLiteral("h1"));
    TrustRecord rec;
    rec.hash = m.manifestHash;
    rec.grants = m.permissions;
    store.save(m.id, rec);
    dispatcher.setTrustStore(&store);

    RpcChannel channel;
    const QJsonObject reply = dispatchOnce(dispatcher, channel, m,
                                           QString::fromLatin1(methods::kConvList), QJsonObject());

    CHECK(reply.value(QStringLiteral("result")).toObject().contains(
        QStringLiteral("conversations")));
    CHECK_EQ(calls, 1);
}

static void testPermissionDeniedWhenManifestChanged()
{
    int calls = 0;
    RpcDispatcher dispatcher;
    dispatcher.setCallbacks(countingCallbacks(&calls));

    MemoryTrustStore store;
    const Manifest m = makeManifest(QStringLiteral("ChatRead"), QStringLiteral("h-new"));

    // 用户信任的是旧清单
    TrustRecord rec;
    rec.hash = QStringLiteral("h-old");
    rec.grants = m.permissions;
    store.save(m.id, rec);
    dispatcher.setTrustStore(&store);

    RpcChannel channel;
    const QJsonObject reply = dispatchOnce(dispatcher, channel, m,
                                           QString::fromLatin1(methods::kConvList), QJsonObject());

    CHECK_EQ(reply.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(),
             int(errors::kPermissionDenied));
    CHECK_EQ(calls, 0);
}

static void testPermissionDeniedWhenNotGranted()
{
    int calls = 0;
    RpcDispatcher dispatcher;
    dispatcher.setCallbacks(countingCallbacks(&calls));

    MemoryTrustStore store;
    // 清单声明了 ChatRead，但用户只授予了别的权限
    const Manifest m = makeManifest(QStringLiteral("ChatRead"), QStringLiteral("h1"));
    TrustRecord rec;
    rec.hash = m.manifestHash;
    rec.grants = QStringList{QStringLiteral("Notify")};
    store.save(m.id, rec);
    dispatcher.setTrustStore(&store);

    RpcChannel channel;
    const QJsonObject reply = dispatchOnce(dispatcher, channel, m,
                                           QString::fromLatin1(methods::kConvList), QJsonObject());

    CHECK_EQ(reply.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(),
             int(errors::kPermissionDenied));
    CHECK_EQ(calls, 0);
}

int runM4Tests()
{
    testPipelineWithoutParticipants();
    testPipelineAllPass();
    testPipelineDropStopsChain();
    testPipelineReplacePropagates();
    testPipelineTimeoutPasses();
    testPipelineRejectsConcurrentRun();

    testPermissionDeniedWhenUntrusted();
    testPermissionDeniedWithoutTrustStore();
    testPermissionGrantedAfterTrust();
    testPermissionDeniedWhenManifestChanged();
    testPermissionDeniedWhenNotGranted();

    std::printf("[m4] 通过 %d 项，失败 %d 项\n", g_pass, g_fail);
    return g_fail;
}
