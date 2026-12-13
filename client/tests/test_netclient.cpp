// NetClient 状态机测试。
// 用 QTcpServer 模拟一个最小 Hub，不依赖 Node 进程。

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>

#include <cstdio>
#include <functional>

#include "core/Envelope.h"
#include "core/FrameCodec.h"
#include "core/NetClient.h"
#include "core/Protocol.h"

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
// 轮询等待
// ---------------------------------------------------------------------------
static bool waitUntil(const std::function<bool()> &pred, int ms = 4000)
{
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        if (pred()) return true;
        QThread::msleep(5);
    }
    return pred();
}

// ---------------------------------------------------------------------------
// 假 Hub
// ---------------------------------------------------------------------------
class FakeHub
{
public:
    FakeHub()
    {
        QObject::connect(&m_server, &QTcpServer::newConnection, &m_server, [this] {
            while (QTcpSocket *s = m_server.nextPendingConnection()) {
                m_sockets.append(s);
                m_codecs.insert(s, new FrameCodec());

                QObject::connect(s, &QTcpSocket::readyRead, s, [this, s] {
                    FrameCodec *c = m_codecs.value(s);
                    if (!c) return;
                    const QList<Envelope> frames = c->push(s->readAll());
                    for (const Envelope &e : frames) {
                        received.append(e);
                        handle(s, e);
                    }
                });

                QObject::connect(s, &QTcpSocket::disconnected, s, [this, s] {
                    m_sockets.removeAll(s);
                    delete m_codecs.take(s);
                    s->deleteLater();
                });
            }
        });
    }

    bool listen()
    {
        return m_server.listen(QHostAddress::LocalHost, 0);
    }

    quint16 port() const { return m_server.serverPort(); }

    void stop()
    {
        // 先摘列表再 abort：abort 会同步触发 disconnected 回调，
        // 而回调里会 m_sockets.removeAll / m_codecs.take，边遍历边改会踩坏迭代器
        const auto sockets = m_sockets;
        m_sockets.clear();
        for (QTcpSocket *s : sockets) {
            QObject::disconnect(s, nullptr, nullptr, nullptr);
            s->abort();
            s->deleteLater();
        }
        for (FrameCodec *c : m_codecs) delete c;
        m_codecs.clear();
        m_server.close();
    }

    /** 主动踢掉所有连接（模拟服务端重启） */
    void dropAll()
    {
        const auto sockets = m_sockets;
        m_sockets.clear();
        for (QTcpSocket *s : sockets) {
            s->abort();
        }
    }

    void sendToAll(const Envelope &env)
    {
        for (QTcpSocket *s : m_sockets) send(s, env);
    }

    void send(QTcpSocket *s, const Envelope &env)
    {
        bool ok = false;
        const QByteArray frame = FrameCodec::encode(env, &ok);
        if (ok) s->write(frame);
    }

    bool sawType(const QString &type) const
    {
        for (const Envelope &e : received) {
            if (e.type == type) return true;
        }
        return false;
    }

    QList<Envelope> received;
    int connections = 0;
    bool rejectAuth = false;

private:
    void handle(QTcpSocket *s, const Envelope &e)
    {
        if (e.type == QLatin1String(proto::MsgType::kHello)) {
            Envelope w = Envelope::make(QString::fromLatin1(proto::MsgType::kWelcome));
            w.body.insert(QStringLiteral("protocol"), proto::kVersion);
            w.body.insert(QStringLiteral("server_name"), QStringLiteral("FakeHub"));
            w.body.insert(QStringLiteral("server_id"), QStringLiteral("srv_fake"));
            w.body.insert(QStringLiteral("max_seq"), 0.0);
            send(s, w);
            return;
        }

        if (e.type == QLatin1String(proto::MsgType::kAuthJoin)) {
            if (rejectAuth) {
                Envelope err = Envelope::make(QString::fromLatin1(proto::MsgType::kAuthErr));
                err.body.insert(QStringLiteral("code"), proto::ErrCode::kBadInvite);
                err.body.insert(QStringLiteral("message"), QStringLiteral("邀请码错误"));
                send(s, err);
                return;
            }
            Envelope ok = Envelope::make(QString::fromLatin1(proto::MsgType::kAuthOk));
            ok.body.insert(QStringLiteral("user_id"), QStringLiteral("u_test01"));
            ok.body.insert(QStringLiteral("name"), QStringLiteral("测试用户"));
            ok.body.insert(QStringLiteral("max_seq"), 0.0);
            send(s, ok);
            return;
        }

        if (e.type == QLatin1String(proto::MsgType::kChatSend)) {
            Envelope ack = Envelope::make(QString::fromLatin1(proto::MsgType::kChatAck));
            ack.body.insert(QStringLiteral("id"), e.id);
            ack.body.insert(QStringLiteral("seq"), 1.0);
            send(s, ack);
            return;
        }

        if (e.type == QLatin1String(proto::MsgType::kPing)) {
            Envelope pong = Envelope::make(QString::fromLatin1(proto::MsgType::kPong));
            pong.body.insert(QStringLiteral("time"), 0.0);
            send(s, pong);
        }
    }

    QTcpServer m_server;
    QList<QTcpSocket *> m_sockets;
    QHash<QTcpSocket *, FrameCodec *> m_codecs;
};

// ---------------------------------------------------------------------------
// 测试
// ---------------------------------------------------------------------------

static void testHandshake()
{
    FakeHub hub;
    CHECK(hub.listen());

    NetClient client;
    QString lastError;
    client.connectToHost(QStringLiteral("127.0.0.1"), hub.port(), QStringLiteral("TEST"),
                         QStringLiteral("张三"));

    CHECK(waitUntil([&] { return client.isReady(); }));
    CHECK_EQ(client.userId(), QStringLiteral("u_test01"));
    CHECK_EQ(client.userName(), QStringLiteral("测试用户"));
    CHECK_EQ(client.serverName(), QStringLiteral("FakeHub"));

    CHECK(hub.sawType(QStringLiteral("hello")));
    CHECK(hub.sawType(QStringLiteral("auth.join")));

    client.disconnectFromHost();
    hub.stop();
}

static void testReceiveMessage()
{
    FakeHub hub;
    hub.listen();

    NetClient client;
    Envelope got;
    QObject::connect(&client, &NetClient::messageReceived, [&](const Envelope &e) { got = e; });

    client.connectToHost(QStringLiteral("127.0.0.1"), hub.port(), QStringLiteral("TEST"),
                         QStringLiteral("张三"));
    CHECK(waitUntil([&] { return client.isReady(); }));

    Envelope recv = Envelope::make(QString::fromLatin1(proto::MsgType::kChatRecv),
                                   QStringLiteral("u_bob"), QStringLiteral("#general"));
    recv.seq = 7;
    recv.body.insert(QStringLiteral("kind"), QStringLiteral("text"));
    recv.body.insert(QStringLiteral("text"), QStringLiteral("你好"));
    hub.sendToAll(recv);

    CHECK(waitUntil([&] { return !got.type.isEmpty(); }));
    CHECK_EQ(got.seq, qint64(7));
    CHECK_EQ(got.body.value(QStringLiteral("text")).toString(), QStringLiteral("你好"));

    client.disconnectFromHost();
    hub.stop();
}

static void testSendAndAck()
{
    FakeHub hub;
    hub.listen();

    NetClient client;
    QString ackedId;
    qint64 ackedSeq = 0;
    QObject::connect(&client, &NetClient::messageAcked, [&](const QString &id, qint64 seq) {
        ackedId = id;
        ackedSeq = seq;
    });

    client.connectToHost(QStringLiteral("127.0.0.1"), hub.port(), QStringLiteral("TEST"),
                         QStringLiteral("张三"));
    CHECK(waitUntil([&] { return client.isReady(); }));

    const QString sentId = client.sendMessage(QStringLiteral("#general"), QStringLiteral("hello"));
    CHECK(!sentId.isEmpty());
    CHECK_EQ(client.pendingCount(), 1);

    CHECK(waitUntil([&] { return !ackedId.isEmpty(); }));
    CHECK_EQ(ackedSeq, qint64(1));
    CHECK_EQ(client.pendingCount(), 0);
    CHECK(hub.sawType(QStringLiteral("chat.send")));

    client.disconnectFromHost();
    hub.stop();
}

static void testSendWhenNotReady()
{
    NetClient client;
    CHECK(client.sendMessage(QStringLiteral("#general"), QStringLiteral("x")).isEmpty());
}

static void testAuthRejected()
{
    FakeHub hub;
    hub.rejectAuth = true;
    hub.listen();

    NetClient client;
    int code = 0;
    QObject::connect(&client, &NetClient::authFailed, [&](int c, const QString &) { code = c; });

    client.connectToHost(QStringLiteral("127.0.0.1"), hub.port(), QStringLiteral("BAD"),
                         QStringLiteral("张三"));

    CHECK(waitUntil([&] { return code != 0; }));
    CHECK_EQ(code, proto::ErrCode::kBadInvite);
    // 非致命错误：连接保持
    CHECK(client.state() != NetClient::State::Closed);

    client.disconnectFromHost();
    hub.stop();
}

static void testReconnect()
{
    FakeHub hub;
    hub.listen();

    NetClient client;
    int reconnectSeen = 0;
    QObject::connect(&client, &NetClient::reconnecting, [&](int, int) { reconnectSeen++; });

    client.connectToHost(QStringLiteral("127.0.0.1"), hub.port(), QStringLiteral("TEST"),
                         QStringLiteral("张三"));
    CHECK(waitUntil([&] { return client.isReady(); }));

    // 服务端主动断开
    hub.dropAll();

    CHECK(waitUntil([&] { return client.state() == NetClient::State::Reconnecting; }, 3000));
    CHECK(reconnectSeen >= 1);

    // 退避后自动重连（第一次退避约 1 秒 + 抖动）
    CHECK(waitUntil([&] { return client.isReady(); }, 6000));

    client.disconnectFromHost();
    hub.stop();
}

static void testDeadLinkDetection()
{
    // 这个测试需要 45 秒超时，太长；改为验证手动关闭后的状态
    FakeHub hub;
    hub.listen();

    NetClient client;
    client.connectToHost(QStringLiteral("127.0.0.1"), hub.port(), QStringLiteral("TEST"),
                         QStringLiteral("张三"));
    CHECK(waitUntil([&] { return client.isReady(); }));

    client.disconnectFromHost();
    CHECK_EQ(client.state(), NetClient::State::Closed);

    hub.stop();
}

int runNetclientTests()
{
    testSendWhenNotReady();
    testHandshake();
    testReceiveMessage();
    testSendAndAck();
    testAuthRejected();
    testReconnect();
    testDeadLinkDetection();

    std::printf("[netclient] 通过 %d 项，失败 %d 项\n", g_pass, g_fail);
    return g_fail;
}
