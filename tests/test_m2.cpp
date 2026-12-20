// M2 测试：事件总线的订阅/异步派发，RPC 分发的方法与错误码。

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QTimer>

#include <cstdio>
#include <memory>

#include "plugin-api.h"
#include "xpr/EventBus.h"
#include "xpr/HostCallbacks.h"
#include "xpr/Manifest.h"
#include "xpr/RpcChannel.h"
#include "xpr/RpcDispatcher.h"
#include "xpr/SecretCrypto.h"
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
    CHECK(got.contains(QStringLiteral("a:ChatMessageInbound")));
    CHECK(got.contains(QStringLiteral("b:PresenceChanged")));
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
                            const QJsonObject &, QString *error) -> QString {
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

    const Manifest m = manifestWith(QStringLiteral("PingPong"),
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
    CHECK_EQ(host.lastVia, QStringLiteral("PingPong")); // via 由内核强制注入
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

    // 清单里没声明 ChatRead，但 M2 只记录不拦截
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
    good.insert(QStringLiteral("slot"), QStringLiteral("StatusbarRight"));
    good.insert(QStringLiteral("text"), QStringLiteral("运行中"));
    dispatch(disp, ch, m, QString::fromLatin1(methods::kUiStatusBarSet), good);
    CHECK_EQ(host.lastStatusBarText, QStringLiteral("运行中"));
}

// ---------------------------------------------------------------------------
// host.file.*（文件传输宿主代理，权限 FileTransfer）
// ---------------------------------------------------------------------------

static void testRpcFileRequiresPermission()
{
    HostCallbacks cb;
    cb.fileService = []() {
        QJsonObject o;
        o.insert(QStringLiteral("port"), 1);
        return o;
    };
    RpcDispatcher disp;
    disp.setCallbacks(cb);
    RpcChannel ch;

    // 清单只有别的权限、没授予 FileTransfer：必须 -32003 + data.required
    const Manifest m = manifestWith(QStringLiteral("file-denied"),
                                    { QString::fromLatin1(permissions::kChatRead) });
    const QJsonObject reply =
        dispatch(disp, ch, m, QString::fromLatin1(methods::kHostFileService), QJsonObject());
    const QJsonObject err = reply.value(QStringLiteral("error")).toObject();
    CHECK_EQ(err.value(QStringLiteral("code")).toInt(), int(errors::kPermissionDenied));
    CHECK_EQ(err.value(QStringLiteral("data")).toObject().value(QStringLiteral("required")).toString(),
             QStringLiteral("FileTransfer"));
}

static void testRpcFileServiceAndDialogs()
{
    bool serviceEnabled = true;
    HostCallbacks cb;
    cb.fileService = [&serviceEnabled]() {
        QJsonObject o;
        if (serviceEnabled) {
            o.insert(QStringLiteral("host"), QStringLiteral("127.0.0.1"));
            o.insert(QStringLiteral("port"), 8419);
            o.insert(QStringLiteral("token"), QStringLiteral("tok-1"));
            o.insert(QStringLiteral("maxSize"), double(1024));
        }
        return o;
    };
    bool lastSave = false;
    QString lastSuggested;
    bool cancelPick = false;
    cb.filePick = [&](bool save, const QString &suggestedName) -> QJsonObject {
        lastSave = save;
        lastSuggested = suggestedName;
        QJsonObject o;
        if (cancelPick) {
            o.insert(QStringLiteral("cancelled"), true);
        } else {
            o.insert(QStringLiteral("path"),
                     save ? QStringLiteral("C:/tmp/save.txt") : QStringLiteral("C:/tmp/pick.txt"));
        }
        return o;
    };

    RpcDispatcher disp;
    disp.setCallbacks(cb);
    RpcChannel ch;
    const Manifest m = manifestWith(QStringLiteral("file-ok"),
                                    { QString::fromLatin1(permissions::kFileTransfer) });

    QJsonObject svc = dispatch(disp, ch, m, QString::fromLatin1(methods::kHostFileService), QJsonObject())
                          .value(QStringLiteral("result"))
                          .toObject();
    CHECK_EQ(svc.value(QStringLiteral("port")).toInt(), 8419);
    CHECK_EQ(svc.value(QStringLiteral("token")).toString(), QStringLiteral("tok-1"));
    CHECK_EQ(svc.value(QStringLiteral("maxSize")).toInt(), 1024);

    // 未启用文件服务 → 返回空对象（不是错误）
    serviceEnabled = false;
    const QJsonObject none =
        dispatch(disp, ch, m, QString::fromLatin1(methods::kHostFileService), QJsonObject())
            .value(QStringLiteral("result"))
            .toObject();
    CHECK(none.isEmpty());
    serviceEnabled = true;

    const QJsonObject picked =
        dispatch(disp, ch, m, QString::fromLatin1(methods::kHostFilePickOpen), QJsonObject())
            .value(QStringLiteral("result"))
            .toObject();
    CHECK_EQ(picked.value(QStringLiteral("path")).toString(), QStringLiteral("C:/tmp/pick.txt"));
    CHECK(!lastSave);

    QJsonObject sp;
    sp.insert(QStringLiteral("suggestedName"), QStringLiteral("a.txt"));
    const QJsonObject saved =
        dispatch(disp, ch, m, QString::fromLatin1(methods::kHostFilePickSave), sp)
            .value(QStringLiteral("result"))
            .toObject();
    CHECK(lastSave);
    CHECK_EQ(lastSuggested, QStringLiteral("a.txt"));
    CHECK_EQ(saved.value(QStringLiteral("path")).toString(), QStringLiteral("C:/tmp/save.txt"));

    cancelPick = true;
    const QJsonObject cancelled =
        dispatch(disp, ch, m, QString::fromLatin1(methods::kHostFilePickOpen), QJsonObject())
            .value(QStringLiteral("result"))
            .toObject();
    CHECK(cancelled.value(QStringLiteral("cancelled")).toBool());
}

static void testRpcFileSendAsMessage()
{
    HostCallbacks cb;
    QString gotConv;
    QJsonObject gotFile;
    cb.sendFileMessage = [&](const QString &conv, const QJsonObject &file, QString *) -> QString {
        gotConv = conv;
        gotFile = file;
        return QStringLiteral("msg-file-1");
    };

    RpcDispatcher disp;
    disp.setCallbacks(cb);
    RpcChannel ch;
    const Manifest m = manifestWith(QStringLiteral("file-ok"),
                                    { QString::fromLatin1(permissions::kFileTransfer) });

    QJsonObject file;
    file.insert(QStringLiteral("id"), QStringLiteral("f1"));
    file.insert(QStringLiteral("name"), QStringLiteral("a.txt"));
    file.insert(QStringLiteral("size"), double(7));
    file.insert(QStringLiteral("secret"), QStringLiteral("drop-me"));
    QJsonObject params;
    params.insert(QStringLiteral("conversationId"), QStringLiteral("#general"));
    params.insert(QStringLiteral("file"), file);

    const QJsonObject reply =
        dispatch(disp, ch, m, QString::fromLatin1(methods::kHostFileSendAsMessage), params);
    CHECK_EQ(reply.value(QStringLiteral("result")).toObject().value(QStringLiteral("id")).toString(),
             QStringLiteral("msg-file-1"));
    CHECK_EQ(gotConv, QStringLiteral("#general"));
    CHECK_EQ(gotFile.value(QStringLiteral("id")).toString(), QStringLiteral("f1"));
    CHECK(!gotFile.contains(QStringLiteral("secret"))); // 白名单投影

    // 缺 file.id → -32602
    QJsonObject bad;
    bad.insert(QStringLiteral("conversationId"), QStringLiteral("#general"));
    bad.insert(QStringLiteral("file"), QJsonObject());
    const QJsonObject badReply =
        dispatch(disp, ch, m, QString::fromLatin1(methods::kHostFileSendAsMessage), bad);
    CHECK_EQ(badReply.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(),
             int(errors::kInvalidParams));
}

static void testRpcFileProxyUploadIsAsync()
{
    HostCallbacks cb;
    QString gotPath;
    auto pendingDone = std::make_shared<std::function<void(const QJsonObject &)>>();
    cb.fileUpload = [&](const QString &, const QString &path,
                        std::function<void(const QJsonObject &)> done) {
        gotPath = path;
        *pendingDone = std::move(done);
    };

    RpcDispatcher disp;
    disp.setCallbacks(cb);
    MemoryTrustStore store;
    disp.setTrustStore(&store);
    RpcChannel ch;

    const Manifest m = manifestWith(QStringLiteral("file-proxy"),
                                    { QString::fromLatin1(permissions::kFileTransfer) });
    TrustRecord rec;
    rec.hash = m.manifestHash;
    rec.grants = m.permissions;
    store.save(m.id, rec);

    QByteArray reply;
    QObject::connect(&ch, &RpcChannel::sendLine,
                     [&reply](const QByteArray &line) { reply.append(line); });

    QJsonObject params;
    params.insert(QStringLiteral("path"), QStringLiteral("C:/tmp/a.bin"));
    disp.handle(m.id, QString::fromLatin1(methods::kHostFileUpload), QJsonValue(7), params, &ch, m);

    // 代理是异步的：此刻还没有回包，但宿主已被调用
    CHECK(reply.isEmpty());
    CHECK_EQ(gotPath, QStringLiteral("C:/tmp/a.bin"));
    CHECK(*pendingDone != nullptr);

    QJsonObject meta;
    meta.insert(QStringLiteral("id"), QStringLiteral("f1"));
    meta.insert(QStringLiteral("name"), QStringLiteral("a.bin"));
    QJsonObject ok;
    ok.insert(QStringLiteral("ok"), true);
    ok.insert(QStringLiteral("meta"), meta);
    (*pendingDone)(ok);

    const QJsonObject res = QJsonDocument::fromJson(reply).object();
    CHECK_EQ(res.value(QStringLiteral("id")).toInt(), 7);
    CHECK_EQ(res.value(QStringLiteral("result")).toObject().value(QStringLiteral("meta")).toObject()
                 .value(QStringLiteral("id")).toString(),
             QStringLiteral("f1"));

    // 失败路径：失败结果 → error 回包（-32004）
    reply.clear();
    *pendingDone = nullptr;
    disp.handle(m.id, QString::fromLatin1(methods::kHostFileUpload), QJsonValue(8), params, &ch, m);
    QJsonObject fail;
    fail.insert(QStringLiteral("ok"), false);
    fail.insert(QStringLiteral("error"), QStringLiteral("磁盘已满"));
    (*pendingDone)(fail);
    const QJsonObject errReply = QJsonDocument::fromJson(reply).object();
    CHECK_EQ(errReply.value(QStringLiteral("id")).toInt(), 8);
    CHECK_EQ(errReply.value(QStringLiteral("error")).toObject().value(QStringLiteral("code")).toInt(),
             int(errors::kInvalidState));
    CHECK(errReply.value(QStringLiteral("error")).toObject().value(QStringLiteral("message"))
              .toString().contains(QStringLiteral("磁盘已满")));

    // 缺 path → -32602
    reply.clear();
    disp.handle(m.id, QString::fromLatin1(methods::kHostFileUpload), QJsonValue(9), QJsonObject(), &ch, m);
    CHECK_EQ(QJsonDocument::fromJson(reply).object().value(QStringLiteral("error")).toObject()
                 .value(QStringLiteral("code")).toInt(),
             int(errors::kInvalidParams));
}

static void testRpcChannelCancelAllFailsPending()
{
    RpcChannel ch;
    int failed = 0;
    int lastCode = 0;
    QList<int> failedIds;
    QObject::connect(&ch, &RpcChannel::callFailed, [&](int id, int code, const QString &) {
        ++failed;
        failedIds.append(id);
        lastCode = code;
    });
    const int a = ch.call(QStringLiteral("HostPing"), QJsonObject(), 10000);
    const int b = ch.call(QStringLiteral("HostPing"), QJsonObject(), 10000);
    CHECK_EQ(ch.pendingCount(), 2);
    ch.cancelAll();
    CHECK_EQ(ch.pendingCount(), 0);
    CHECK_EQ(failed, 2);
    CHECK(failedIds.contains(a));
    CHECK(failedIds.contains(b));
    CHECK_EQ(lastCode, int(errors::kInvalidState));
    ch.cancelAll();
    CHECK_EQ(failed, 2);
}

static void testConfigSchemaAndSecret()
{
    QJsonArray fields;
    {
        QJsonObject f;
        f.insert(QStringLiteral("key"), QStringLiteral("apiKey"));
        f.insert(QStringLiteral("type"), QStringLiteral("string"));
        f.insert(QStringLiteral("title"), QStringLiteral("API Key"));
        f.insert(QStringLiteral("secret"), true);
        fields.append(f);
    }
    {
        QJsonObject f;
        f.insert(QStringLiteral("key"), QStringLiteral("mode"));
        f.insert(QStringLiteral("type"), QStringLiteral("enum"));
        f.insert(QStringLiteral("options"), QJsonArray{ QStringLiteral("fast"), QStringLiteral("safe") });
        f.insert(QStringLiteral("default"), QStringLiteral("fast"));
        fields.append(f);
    }
    {
        QJsonObject f;
        f.insert(QStringLiteral("key"), QStringLiteral("bad key!"));
        f.insert(QStringLiteral("type"), QStringLiteral("string"));
        fields.append(f);
    }
    {
        QJsonObject f;
        f.insert(QStringLiteral("key"), QStringLiteral("apiKey"));
        f.insert(QStringLiteral("type"), QStringLiteral("int"));
        fields.append(f);
    }
    QJsonObject config;
    config.insert(QStringLiteral("fields"), fields);
    QJsonObject contributes;
    contributes.insert(QStringLiteral("configuration"), config);
    QJsonObject root;
    root.insert(QStringLiteral("id"), QStringLiteral("demo"));
    root.insert(QStringLiteral("name"), QStringLiteral("演示"));
    root.insert(QStringLiteral("version"), QStringLiteral("1.0.0"));
    root.insert(QStringLiteral("type"), QStringLiteral("tool"));
    root.insert(QStringLiteral("entry"), QStringLiteral("run.exe"));
    root.insert(QStringLiteral("contributes"), contributes);

    const Manifest m = parseManifestJson(root, QString());
    CHECK_EQ(m.configFields.size(), 2);
    CHECK_EQ(m.configFields.at(0).key, QStringLiteral("apiKey"));
    CHECK(m.configFields.at(0).secret);
    CHECK_EQ(m.configFields.at(1).type, QStringLiteral("enum"));
    CHECK_EQ(m.configFields.at(1).options.size(), 2);
    CHECK(m.configFields.at(1).hasDefault);
    CHECK_EQ(m.configFields.at(1).defaultValue.toString(), QStringLiteral("fast"));

    // DPAPI 加密往返：存储值不是明文、带 dpapi: 前缀，可解密回原文
    QString err;
    const QString enc = protectSecret(QStringLiteral("s3cr3t-token"), &err);
    CHECK(err.isEmpty());
    CHECK(isProtectedSecret(enc));
    CHECK(!enc.contains(QStringLiteral("s3cr3t-token")));
    CHECK_EQ(unprotectSecret(enc, &err), QStringLiteral("s3cr3t-token"));
    CHECK(err.isEmpty());

    // RpcDispatcher 配置读写：secret 字段在 QSettings 中加密保存，get 返回明文。
    // 测试进程默认没有 organizationName，QSettings 会处于 AccessError（写不进去）；
    // 这里临时设置独立的 org/app 作用域，测试结束恢复。
    const QString oldOrg = QCoreApplication::organizationName();
    const QString oldApp = QCoreApplication::applicationName();
    const QSettings::Format oldFormat = QSettings::defaultFormat();
    QCoreApplication::setOrganizationName(QStringLiteral("TYChat-Tests"));
    QCoreApplication::setApplicationName(QStringLiteral("tychat-tests-cfgtest"));
    // 测试进程不写注册表：改写到 build/tmp 下的 ini（避免依赖系统注册表/APPDATA 权限）
    QSettings::setDefaultFormat(QSettings::IniFormat);
    const QString cfgDir = QDir(QCoreApplication::applicationDirPath())
                               .absoluteFilePath(QStringLiteral("../../tmp/cfgtest-settings"));
    QDir().mkpath(cfgDir);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, cfgDir);
    RpcDispatcher disp;
    RpcChannel ch;
    Manifest cm = manifestWith(QStringLiteral("cfgtest"), {});
    cm.configFields = m.configFields;
    QJsonObject params;
    params.insert(QStringLiteral("key"), QStringLiteral("apiKey"));
    params.insert(QStringLiteral("value"), QStringLiteral("my-secret"));
    QJsonObject reply = dispatch(disp, ch, cm, QString::fromLatin1(methods::kHostConfigSet), params);
    CHECK(reply.value(QStringLiteral("error")).isUndefined());
    QSettings s;
    const QString stored = s.value(QStringLiteral("plugins/cfgtest/apiKey")).toString();
    CHECK(isProtectedSecret(stored));
    CHECK(!stored.contains(QStringLiteral("my-secret")));
    QJsonObject gp;
    gp.insert(QStringLiteral("key"), QStringLiteral("apiKey"));
    reply = dispatch(disp, ch, cm, QString::fromLatin1(methods::kHostConfigGet), gp);
    CHECK_EQ(reply.value(QStringLiteral("result")).toObject().value(QStringLiteral("value")).toString(),
             QStringLiteral("my-secret"));
    s.remove(QStringLiteral("plugins/cfgtest"));
    s.sync();
    QSettings::setDefaultFormat(oldFormat);
    QCoreApplication::setOrganizationName(oldOrg);
    QCoreApplication::setApplicationName(oldApp);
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
    testRpcFileRequiresPermission();
    testRpcFileServiceAndDialogs();
    testRpcFileSendAsMessage();
    testRpcFileProxyUploadIsAsync();
    testRpcChannelCancelAllFailsPending();
    testConfigSchemaAndSecret();

    std::printf("[m2] 通过 %d 项，失败 %d 项\n", g_pass, g_fail);
    return g_fail;
}
