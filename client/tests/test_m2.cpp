// M2 测试：事件总线的订阅/异步派发，RPC 分发的方法与错误码。

#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>

#include <cstdio>

#include "plugin-api.h"
#include "xpr/EventBus.h"
#include "xpr/HostCallbacks.h"
#include "xpr/Manifest.h"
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
// EventBus
// ---------------------------------------------------------------------------

static void testEventBusFiltersBySubscription()
{
    EventBus bus;
    QStringList got;
    QObject::connect(&bus, &EventBus::deliver,
                     [&](const QString &id, const QString &topic, const QJsonObject &) {
                         got.append(id + QLatin1Char(':') + topic);
                     });

    bus.subscribe(QStringLiteral("a"), {QString::fromLatin1(events::kMessageInbound)});
    bus.subscribe(QStringLiteral("b"), {QString::fromLatin1(events::kPresenceChanged)});

    bus.publish(QString::fromLatin1(events::kMessageInbound), QJsonObject());
    bus.publish(QString::fromLatin1(events::kPresenceChanged), QJsonObject());
    bus.publish(QStringLiteral("nobody.listens"), QJsonObject()); // 无人订阅
    bus.flushNow();

    CHECK_EQ(got.size(), 2);
    CHECK(got.contains(QStringLiteral("a:chat.message.inbound")));
    CHECK(got.contains(QStringLiteral("b:presence.changed")));
}

static void testEventBusUnsubscribeStopsDelivery()
{
    EventBus bus;
    int count = 0;
    QObject::connect(&bus, &EventBus::deliver, [&](const QString &, const QString &, const QJsonObject &) {
        ++count;
    });

    bus.subscribe(QStringLiteral("a"), {QStringLiteral("x")});
    bus.unsubscribe(QStringLiteral("a"));
    bus.publish(QStringLiteral("x"), QJsonObject());
    bus.flushNow();

    CHECK_EQ(count, 0);
    CHECK_EQ(bus.subscriberCount(), 0);
}

static void testEventBusIsAsync()
{
    EventBus bus;
    int count = 0;
    QObject::connect(&bus, &EventBus::deliver, [&](const QString &, const QString &, const QJsonObject &) {
        ++count;
    });

    bus.subscribe(QStringLiteral("a"), {QStringLiteral("x")});
    bus.publish(QStringLiteral("x"), QJsonObject());
    CHECK_EQ(count, 0); // 入队即可，不阻塞调用方

    QEventLoop loop;
    QTimer::singleShot(100, &loop, &QEventLoop::quit);
    loop.exec();
    CHECK_EQ(count, 1);
}

// ---------------------------------------------------------------------------
// RpcDispatcher
// ---------------------------------------------------------------------------

namespace {

struct FakeHost
{
    QString lastConversation;
    QString lastText;
    QString lastVia;
    QString lastNotifyTitle;
    QString lastStatusBarText;
    int sendCount = 0;

    HostCallbacks callbacks();
};

HostCallbacks FakeHost::callbacks()
{
    HostCallbacks cb;

    cb.sendMessage = [this](const QString &conv, const QString &text, const QString &via,
                            QString *error) -> QString {
        ++sendCount;
        lastConversation = conv;
        lastText = text;
        lastVia = via;
        if (conv.isEmpty()) {
            if (error) *error = QStringLiteral("bad conv");
            return QString();
        }
        return QStringLiteral("msg-1");
    };

    cb.conversations = []() -> QJsonArray {
        QJsonObject c;
        c.insert(QStringLiteral("id"), QStringLiteral("#general"));
        c.insert(QStringLiteral("kind"), QStringLiteral("group"));
        c.insert(QStringLiteral("title"), QStringLiteral("general"));
        c.insert(QStringLiteral("lastSeq"), double(3));
        c.insert(QStringLiteral("unread"), 1);
        return QJsonArray{c};
    };

    cb.history = [](const QString &conv, int limit) -> QJsonArray {
        QJsonObject m;
        m.insert(QStringLiteral("id"), QStringLiteral("m1"));
        m.insert(QStringLiteral("conversationId"), conv);
        m.insert(QStringLiteral("text"), QStringLiteral("hello"));
        m.insert(QStringLiteral("seq"), double(1));
        Q_UNUSED(limit);
        return QJsonArray{m};
    };

    cb.notify = [this](const QString &, const QString &title, const QString &) {
        lastNotifyTitle = title;
    };

    cb.setStatusBar = [this](const QString &, const QString &text, int) {
        lastStatusBarText = text;
    };

    return cb;
}

} // namespace

/** 发一条请求并返回解析后的回包（同步，因为 Dispatcher 是同步实现） */
static QJsonObject dispatch(RpcDispatcher &disp, RpcChannel &ch, const Manifest &manifest,
                            const QString &method, const QJsonObject &params)
{
    // 测试默认：用户已信任当前清单，并授予清单声明的全部权限。
    // 需要验证「未授权」路径的用例，应传入空 permissions 的 manifest。
    static MemoryTrustStore store;
    disp.setTrustStore(&store);
    TrustRecord rec;
    rec.hash = manifest.manifestHash;
    rec.grants = manifest.permissions;
    store.save(manifest.id, rec);

    QByteArray reply;
    const auto conn = QObject::connect(&ch, &RpcChannel::sendLine,
                                       [&reply](const QByteArray &line) { reply = line; });

    disp.handle(manifest.id, method, QJsonValue(1), params, &ch, manifest);
    QObject::disconnect(conn);

    return QJsonDocument::fromJson(reply).object();
}

static Manifest manifestWith(const QString &id, const QStringList &permissions)
{
    Manifest m;
    m.id = id;
    m.name = id;
    m.version = QStringLiteral("1.0.0");
    m.valid = true;
    m.permissions = permissions;
    m.manifestHash = QStringLiteral("test-hash");
    return m;
}

static void testRpcChatSendAsUser()
{
    FakeHost host;
    RpcDispatcher disp;
    disp.setCallbacks(host.callbacks());
    RpcChannel ch;

    const Manifest m = manifestWith(QStringLiteral("pingpong"),
                                    {QString::fromLatin1(permissions::kChatSendAsUser)});

    QJsonObject params;
    params.insert(QStringLiteral("conversationId"), QStringLiteral("#general"));
    params.insert(QStringLiteral("text"), QStringLiteral("pong"));

    const QJsonObject reply = dispatch(disp, ch, m, QString::fromLatin1(methods::kChatSendAsUser), params);

    CHECK_EQ(reply.value(QStringLiteral("result")).toObject().value(QStringLiteral("id")).toString(),
             QStringLiteral("msg-1"));
    CHECK_EQ(host.sendCount, 1);
    CHECK_EQ(host.lastConversation, QStringLiteral("#general"));
    CHECK_EQ(host.lastText, QStringLiteral("pong"));
    CHECK_EQ(host.lastVia, QStringLiteral("pingpong")); // via 由内核强制注入
}

static void testRpcMissingParams()
{
    FakeHost host;
    RpcDispatcher disp;
    disp.setCallbacks(host.callbacks());
    RpcChannel ch;

    // 声明了权限才能走到参数校验
    const Manifest m = manifestWith(QStringLiteral("p"),
                                    {QString::fromLatin1(permissions::kChatSendAsUser)});
    const QJsonObject reply = dispatch(disp, ch, m, QString::fromLatin1(methods::kChatSendAsUser),
                                       QJsonObject());

    CHECK_EQ(reply.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(),
             int(errors::kInvalidParams));
    CHECK_EQ(host.sendCount, 0);
}

static void testRpcUnknownMethod()
{
    FakeHost host;
    RpcDispatcher disp;
    disp.setCallbacks(host.callbacks());
    RpcChannel ch;

    const Manifest m = manifestWith(QStringLiteral("p"), {});
    const QJsonObject reply = dispatch(disp, ch, m, QStringLiteral("nope.nothing"), QJsonObject());

    CHECK_EQ(reply.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(),
             int(errors::kMethodNotFound));
}

static void testRpcConversationsAndHistory()
{
    FakeHost host;
    RpcDispatcher disp;
    disp.setCallbacks(host.callbacks());
    RpcChannel ch;

    const Manifest m = manifestWith(QStringLiteral("p"),
                                    {QString::fromLatin1(permissions::kChatRead)});

    const QJsonObject listReply = dispatch(disp, ch, m, QString::fromLatin1(methods::kConvList), QJsonObject());
    const QJsonArray convs = listReply.value(QStringLiteral("result")).toObject()
                                 .value(QStringLiteral("conversations")).toArray();
    CHECK_EQ(convs.size(), 1);
    CHECK_EQ(convs.first().toObject().value(QStringLiteral("id")).toString(),
             QStringLiteral("#general"));

    QJsonObject hp;
    hp.insert(QStringLiteral("conversationId"), QStringLiteral("#general"));
    const QJsonObject histReply = dispatch(disp, ch, m, QString::fromLatin1(methods::kChatHistory), hp);
    const QJsonArray msgs = histReply.value(QStringLiteral("result")).toObject()
                                .value(QStringLiteral("messages")).toArray();
    CHECK_EQ(msgs.size(), 1);
  CHECK_EQ(msgs.first().toObject().value(QStringLiteral("text")).toString(),
           QStringLiteral("hello"));
}

static void testRpcPermissionIsNoted()
{
    FakeHost host;
    RpcDispatcher disp;
    disp.setCallbacks(host.callbacks());
    RpcChannel ch;

    QString noted;
    QObject::connect(&disp, &RpcDispatcher::permissionNoted,
                     [&](const QString &, const QString &perm) { noted = perm; });

    // 清单里没声明 chat.read，但 M2 只记录不拦截
    const Manifest m = manifestWith(QStringLiteral("p"), {});
    dispatch(disp, ch, m, QString::fromLatin1(methods::kConvList), QJsonObject());

    CHECK_EQ(noted, QString::fromLatin1(permissions::kChatRead));
}

static void testRpcStatusBarSlotValidation()
{
    FakeHost host;
    RpcDispatcher disp;
    disp.setCallbacks(host.callbacks());
    RpcChannel ch;

    const Manifest m = manifestWith(QStringLiteral("p"), {});

    QJsonObject bad;
    bad.insert(QStringLiteral("slot"), QStringLiteral("nowhere"));
    bad.insert(QStringLiteral("text"), QStringLiteral("x"));
    const QJsonObject badReply = dispatch(disp, ch, m, QString::fromLatin1(methods::kUiStatusBarSet), bad);
    CHECK_EQ(badReply.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(),
             int(errors::kInvalidParams));

    QJsonObject good;
    good.insert(QStringLiteral("slot"), QStringLiteral("statusbar.right"));
    good.insert(QStringLiteral("text"), QStringLiteral("运行中"));
    dispatch(disp, ch, m, QString::fromLatin1(methods::kUiStatusBarSet), good);
    CHECK_EQ(host.lastStatusBarText, QStringLiteral("运行中"));
}

int runM2Tests()
{
    testEventBusFiltersBySubscription();
    testEventBusUnsubscribeStopsDelivery();
    testEventBusIsAsync();

    testRpcChatSendAsUser();
    testRpcMissingParams();
    testRpcUnknownMethod();
    testRpcConversationsAndHistory();
    testRpcPermissionIsNoted();
    testRpcStatusBarSlotValidation();

    std::printf("[m2] 通过 %d 项，失败 %d 项\n", g_pass, g_fail);
    return g_fail;
}
