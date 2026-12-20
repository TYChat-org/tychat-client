#include "core/NetClient.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonValue>
#include <QRandomGenerator>

#include "core/Protocol.h"

namespace tychat {

namespace {

qint64 nowMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}

} // namespace

NetClient::NetClient(QObject *parent)
    : QObject(parent)
{
    m_heartbeatTimer.setInterval(proto::kPingIntervalMs);
    m_aliveTimer.setInterval(5000);
    m_connectTimer.setSingleShot(true);
    m_connectTimer.setInterval(5000);
    m_reconnectTimer.setSingleShot(true);

    connect(&m_heartbeatTimer, &QTimer::timeout, this, &NetClient::onHeartbeat);
    connect(&m_aliveTimer, &QTimer::timeout, this, &NetClient::onCheckAlive);
    connect(&m_connectTimer, &QTimer::timeout, this, &NetClient::onConnectTimeout);
    connect(&m_reconnectTimer, &QTimer::timeout, this, &NetClient::onReconnectTimeout);
}

NetClient::~NetClient()
{
    m_manualClose = true;
    teardownSocket();
}

// ---------------------------------------------------------------------------
// 公共接口
// ---------------------------------------------------------------------------

void NetClient::connectToHost(const QString &host, quint16 port, const QString &invite,
                              const QString &name)
{
    m_host = host;
    m_port = port;
    m_invite = invite;
    m_userName = name.isEmpty() ? QStringLiteral("匿名") : name;
    m_manualClose = false;
    m_backoffIndex = 0;
    m_attempt = 0;

    if (!m_socket) {
        m_socket = new QTcpSocket(this);
        connect(m_socket, &QTcpSocket::connected, this, &NetClient::onConnected);
        connect(m_socket, &QTcpSocket::readyRead, this, &NetClient::onReadyRead);
        connect(m_socket, &QTcpSocket::disconnected, this, &NetClient::onDisconnected);
        connect(m_socket, &QTcpSocket::errorOccurred, this, &NetClient::onSocketError);
    }

    teardownSocket();
    m_codec.reset();
    setState(State::Connecting);
    m_socket->connectToHost(m_host, m_port);
    m_connectTimer.start();
}

void NetClient::disconnectFromHost()
{
    m_manualClose = true;
    m_reconnectTimer.stop();
    m_heartbeatTimer.stop();
    m_aliveTimer.stop();
    m_connectTimer.stop();
    teardownSocket();
    setState(State::Closed);
}

QString NetClient::sendMessage(const QString &to, const QString &text, const QString &replyTo,
                               const QString &via, const QJsonObject &card)
{
    if (m_state != State::Ready) return QString();
    if (text.isEmpty()) return QString();

    Envelope env = Envelope::make(QString::fromLatin1(proto::MsgType::kChatSend), m_userId, to);
    env.body.insert(QStringLiteral("kind"), QStringLiteral("text"));
    env.body.insert(QStringLiteral("text"), text);
    if (!card.isEmpty()) env.body.insert(QStringLiteral("card"), card);
    if (!replyTo.isEmpty()) env.replyTo = replyTo;
    if (!via.isEmpty()) env.via = via;

    const QString id = env.id;
    m_outbox.insert(id, Pending{env, 0});
    sendEnvelope(env);
    return id;
}

QString NetClient::sendFileMessage(const QString &to, const QJsonObject &fileMeta)
{
    if (m_state != State::Ready) return QString();
    if (fileMeta.value(QStringLiteral("id")).toString().isEmpty()) return QString();

    Envelope env = Envelope::make(QString::fromLatin1(proto::MsgType::kChatSend), m_userId, to);

    QJsonObject body;
    body.insert(QStringLiteral("kind"), QStringLiteral("file"));
    body.insert(QStringLiteral("file"), fileMeta);
    env.body = body;

    const QString id = env.id;
    m_outbox.insert(id, Pending{env, 0});
    sendEnvelope(env);
    return id;
}

void NetClient::requestSync(const QString &channel, qint64 afterSeq, int limit)
{
    if (m_state != State::Ready) return;

    Envelope env = Envelope::make(QString::fromLatin1(proto::MsgType::kSyncPull));
    env.body.insert(QStringLiteral("channel"), channel);
    env.body.insert(QStringLiteral("after_seq"), double(afterSeq));
    if (limit > 0) env.body.insert(QStringLiteral("limit"), limit);
    sendEnvelope(env);
}

void NetClient::sendReadMark(const QString &channel, qint64 seq)
{
    if (m_state != State::Ready) return;
    Envelope env = Envelope::make(QString::fromLatin1(proto::MsgType::kReadMark));
    env.body.insert(QStringLiteral("channel"), channel);
    env.body.insert(QStringLiteral("seq"), double(seq));
    sendEnvelope(env);
}

void NetClient::sendTyping(const QString &channel)
{
    if (m_state != State::Ready) return;
    Envelope env = Envelope::make(QString::fromLatin1(proto::MsgType::kTyping));
    env.body.insert(QStringLiteral("channel"), channel);
    sendEnvelope(env);
}

// ---------------------------------------------------------------------------
// socket 事件
// ---------------------------------------------------------------------------

void NetClient::onConnected()
{
    m_connectTimer.stop();
    m_lastFrameAt = nowMs();
    startHandshake();
}

void NetClient::startHandshake()
{
    Envelope hello = Envelope::make(QString::fromLatin1(proto::MsgType::kHello));
    hello.body.insert(QStringLiteral("ver"), proto::kVersion);
    hello.body.insert(QStringLiteral("name"), m_userName);
    sendEnvelope(hello);

    setState(State::Handshaking);
    m_aliveTimer.start();
}

void NetClient::onReadyRead()
{
    if (!m_socket) return;

    const QByteArray chunk = m_socket->readAll();
    const QList<Envelope> frames = m_codec.push(chunk);

    if (m_codec.error() != FrameCodec::Error::None) {
        failConnection(m_codec.errorString());
        return;
    }

    for (const Envelope &env : frames) {
        m_lastFrameAt = nowMs();
        handleEnvelope(env);
        if (m_state == State::Closed) return;
    }
}

void NetClient::handleEnvelope(const Envelope &env)
{
    const QString &type = env.type;

    if (type == QLatin1String(proto::MsgType::kWelcome)) {
        m_maxSeq = env.body.value(QStringLiteral("max_seq")).toInteger(0);
        m_serverName = env.body.value(QStringLiteral("server_name")).toString();

        Envelope join = Envelope::make(QString::fromLatin1(proto::MsgType::kAuthJoin));
        join.body.insert(QStringLiteral("invite"), m_invite);
        sendEnvelope(join);
        setState(State::Authenticating);
        return;
    }

    if (type == QLatin1String(proto::MsgType::kAuthOk)) {
        m_userId = env.body.value(QStringLiteral("user_id")).toString();
        const QString name = env.body.value(QStringLiteral("name")).toString();
        if (!name.isEmpty()) m_userName = name;

        // 文件服务信息（服务端未启用时为 0/空）
        m_fileToken = env.body.value(QStringLiteral("file_token")).toString();
        m_filePort = quint16(env.body.value(QStringLiteral("file_port")).toInt(0));
        m_maxFileSize = env.body.value(QStringLiteral("max_file_size")).toInteger(0);

        m_backoffIndex = 0;
        m_attempt = 0;
        setState(State::Ready);

        m_heartbeatTimer.start();
        m_aliveTimer.start();
        m_lastFrameAt = nowMs();

        // 顺序很重要：必须先补发离线期间积压的消息，再通知上层「已就绪」。
        // 反过来的话，UI 在 ready 槽里发出的新消息会进 outbox，随即被 flushOutbox 重复发送。
        flushOutbox();
        emit ready();
        return;
    }

    if (type == QLatin1String(proto::MsgType::kAuthErr)) {
        const int code = int(env.body.value(QStringLiteral("code")).toInteger(proto::ErrCode::kBadInvite));
        const QString message = env.body.value(QStringLiteral("message")).toString();
        emit authFailed(code, message);
        if (proto::ErrCode::isFatal(code)) {
            m_manualClose = true;
            teardownSocket();
            setState(State::Closed);
        }
        return;
    }

    if (type == QLatin1String(proto::MsgType::kChatRecv)) {
        emit messageReceived(env);
        return;
    }

    if (type == QLatin1String(proto::MsgType::kChatAck)) {
        const QString clientId = env.body.value(QStringLiteral("id")).toString();
        const qint64 seq = env.body.value(QStringLiteral("seq")).toInteger(0);
        m_outbox.remove(clientId);
        emit messageAcked(clientId, seq);
        return;
    }

    if (type == QLatin1String(proto::MsgType::kSyncChunk)) {
        const QString channel = env.body.value(QStringLiteral("channel")).toString();
        const bool hasMore = env.body.value(QStringLiteral("has_more")).toBool(false);
        const qint64 lastSeq = env.body.value(QStringLiteral("last_seq")).toInteger(0);

        QList<Envelope> msgs;
        const QJsonArray arr = env.body.value(QStringLiteral("msgs")).toArray();
        msgs.reserve(arr.size());
        for (const QJsonValue &v : arr) {
            if (!v.isObject()) continue;
            bool ok = false;
            Envelope m = Envelope::fromJson(v.toObject(), &ok);
            if (ok) msgs.append(m);
        }
        emit syncChunk(channel, msgs, hasMore, lastSeq);
        return;
    }

    if (type == QLatin1String(proto::MsgType::kPresence)) {
        emit presenceUpdated(env.body.value(QStringLiteral("users")).toArray());
        return;
    }

    if (type == QLatin1String(proto::MsgType::kError)) {
        const int code = int(env.body.value(QStringLiteral("code")).toInteger(0));
        const QString message = env.body.value(QStringLiteral("message")).toString();
        emit serverError(code, message);
        return;
    }

    if (type == QLatin1String(proto::MsgType::kPong)) {
        return;
    }

    // 未知类型忽略
}

void NetClient::onDisconnected()
{
    m_heartbeatTimer.stop();

    if (m_manualClose) {
        setState(State::Closed);
        return;
    }
    scheduleReconnect();
}

void NetClient::onSocketError(QAbstractSocket::SocketError err)
{
    if (err == QAbstractSocket::RemoteHostClosedError) return; // 交给 disconnected 处理

    emit networkError(QStringLiteral("socket 错误: %1").arg(int(err)));
    if (!m_manualClose) scheduleReconnect();
}

void NetClient::onHeartbeat()
{
    if (m_state != State::Ready) return;
    Envelope ping = Envelope::make(QString::fromLatin1(proto::MsgType::kPing));
    sendEnvelope(ping);
}

void NetClient::onCheckAlive()
{
    if (m_state == State::Idle || m_state == State::Closed || m_state == State::Reconnecting) return;
    if (m_lastFrameAt == 0) return;

    if (nowMs() - m_lastFrameAt > proto::kDeadTimeoutMs) {
        failConnection(QStringLiteral("心跳超时"));
    }
}

void NetClient::onConnectTimeout()
{
    if (m_state == State::Connecting) {
        emit networkError(QStringLiteral("连接超时"));
        teardownSocket();
        scheduleReconnect();
    }
}

void NetClient::onReconnectTimeout()
{
    if (m_manualClose) return;
    if (!m_socket) return;

    m_codec.reset();
    setState(State::Connecting);
    m_socket->connectToHost(m_host, m_port);
    m_connectTimer.start();
}

// ---------------------------------------------------------------------------
// 内部
// ---------------------------------------------------------------------------

void NetClient::sendEnvelope(const Envelope &env)
{
    if (!m_socket || m_socket->state() != QAbstractSocket::ConnectedState) return;

    bool ok = false;
    const QByteArray frame = FrameCodec::encode(env, &ok);
    if (!ok) {
        emit networkError(QStringLiteral("编码失败，消息过大"));
        return;
    }
    m_socket->write(frame);
}

void NetClient::setState(State s)
{
    if (m_state == s) return;
    m_state = s;
    emit stateChanged(s);
}

void NetClient::scheduleReconnect()
{
    if (m_manualClose) {
        setState(State::Closed);
        return;
    }
    if (m_reconnectTimer.isActive()) return; // 已在等待，避免重复调度

    m_attempt++;

    const int idx = qMin(m_backoffIndex, proto::kReconnectBackoffCount - 1);
    const int base = proto::kReconnectBackoffMs[idx];
    m_backoffIndex = qMin(m_backoffIndex + 1, proto::kReconnectBackoffCount - 1);

    // ±20% 抖动，避免多台机器同时重连打爆服务端
    const int jitter = (base * (QRandomGenerator::global()->bounded(41) - 20)) / 100;
    const int delay = qMax(500, base + jitter);

    setState(State::Reconnecting);
    emit reconnecting(m_attempt, delay);
    m_reconnectTimer.start(delay);
}

void NetClient::flushOutbox()
{
    for (auto it = m_outbox.begin(); it != m_outbox.end(); ++it) {
        it->attempts++;
        sendEnvelope(it->env);
    }
}

void NetClient::teardownSocket()
{
    if (!m_socket) return;
    m_socket->abort();
}

void NetClient::failConnection(const QString &reason)
{
    emit networkError(reason);
    m_heartbeatTimer.stop();
    teardownSocket();
    if (m_manualClose) {
        setState(State::Closed);
    } else {
        scheduleReconnect();
    }
}

} // namespace tychat
