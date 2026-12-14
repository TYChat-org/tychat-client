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
    pipeline.setInvoker([](const QString &, Pipeline::Stage, const QJsonObject &,
                           std::function<void(const QJsonObject &)>) {});

    int firstCalls = 0;
    int secondCalls = 0;

    pipeline.run(Pipeline::Stage::Outbound, QJsonObject(), 500,
                 [&](const Pipeline::Result &) { ++firstCalls; });

    // 第一条还没结束，第二条应当立刻返回且不排队
    pipeline.run(Pipeline::Stage::Outbound, QJsonObject(), 500,
                 [&](const Pipeline::Result &) { ++secondCalls; });

    CHECK_EQ(secondCalls, 1);
    CHECK_EQ(firstCalls, 0);
}

// ---------------------------------------------------------------------------
// 权限模式
// ---------------------------------------------------------------------------

static Manifest manifestWithMode(const QString &mode, const QStringList &permissions)
{
    Manifest m;
    m.id = QStringLiteral("p");
    m.name = m.id;
    m.version = QStringLiteral("1.0.0");
    m.valid = true;
    m.permissions = permissions;
    m.permissionsMode = mode;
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

static void testPermissionAdvisoryAllows()
{
    HostCallbacks cb;
    cb.sendMessage = [](const QString &, const QString &, const QString &, QString *) -> QString {
        return QString();
    };
    cb.conversations = []() { return QJsonArray(); };

    RpcDispatcher dispatcher;
    dispatcher.setCallbacks(cb);
    RpcChannel channel;

    QString noted;
    QObject::connect(&dispatcher, &RpcDispatcher::permissionNoted,
                     [&](const QString &, const QString &perm) { noted = perm; });

    // 未声明 chat.read，但处于 advisory：应放行并记录
    const Manifest m = manifestWithMode(QStringLiteral("advisory"), {});
    const QJsonObject reply = dispatchOnce(dispatcher, channel, m,
                                           QString::fromLatin1(methods::kConvList), QJsonObject());

    CHECK(reply.value(QStringLiteral("result")).toObject().contains(
        QStringLiteral("conversations")));
    CHECK_EQ(noted, QString::fromLatin1(permissions::kChatRead));
}

static void testPermissionStrictRejects()
{
    HostCallbacks cb;
    cb.sendMessage = [](const QString &, const QString &, const QString &, QString *) -> QString {
        return QString();
    };
    cb.conversations = []() { return QJsonArray(); };

    RpcDispatcher dispatcher;
    dispatcher.setCallbacks(cb);
    RpcChannel channel;

    const Manifest m = manifestWithMode(QStringLiteral("strict"), {});
    const QJsonObject reply = dispatchOnce(dispatcher, channel, m,
                                           QString::fromLatin1(methods::kConvList), QJsonObject());

    CHECK_EQ(reply.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(),
             int(errors::kPermissionDenied));
}

static void testPermissionStrictWithGrantAllows()
{
    HostCallbacks cb;
    cb.sendMessage = [](const QString &, const QString &, const QString &, QString *) -> QString {
        return QString();
    };
    cb.conversations = []() { return QJsonArray(); };

    RpcDispatcher dispatcher;
    dispatcher.setCallbacks(cb);
    RpcChannel channel;

    const Manifest m = manifestWithMode(QStringLiteral("strict"),
                                        {QString::fromLatin1(permissions::kChatRead)});
    const QJsonObject reply = dispatchOnce(dispatcher, channel, m,
                                           QString::fromLatin1(methods::kConvList), QJsonObject());

    CHECK(reply.value(QStringLiteral("result")).toObject().contains(
        QStringLiteral("conversations")));
}

int runM4Tests()
{
    testPipelineWithoutParticipants();
    testPipelineAllPass();
    testPipelineDropStopsChain();
    testPipelineReplacePropagates();
    testPipelineTimeoutPasses();
    testPipelineRejectsConcurrentRun();

    testPermissionAdvisoryAllows();
    testPermissionStrictRejects();
    testPermissionStrictWithGrantAllows();

    std::printf("[m4] 通过 %d 项，失败 %d 项\n", g_pass, g_fail);
    return g_fail;
}
