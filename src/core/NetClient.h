#pragma once

#include <QHash>
#include <QObject>
#include <QString>
#include <QTcpSocket>
#include <QTimer>

#include "core/Envelope.h"
#include "core/FrameCodec.h"

namespace tychat {

/**
 * 与 Hub 的 TCP 连接管理。
 *
 * 状态机：
 *   Idle → Connecting → Handshaking → Authenticating → Ready
 *            ↓ 失败        ↓ 失败          ↓ 失败
 *        Reconnecting ← ← ← ← ← ← ← ← ← ← ←
 *
 * 职责：
 *  - 建链 / 断链 / 指数退避重连（1,2,4,8,16,30s，±20% 抖动）
 *  - 握手与鉴权
 *  - 心跳保活（15s ping）与死链检测（45s 无帧）
 *  - 待确认消息 outbox，重连后自动补发
 */
class NetClient : public QObject
{
    Q_OBJECT

public:
    enum class State {
        Idle,
        Connecting,
        Handshaking,
        Authenticating,
        Ready,
        Reconnecting,
        Closed,
    };
    Q_ENUM(State)

    explicit NetClient(QObject *parent = nullptr);
    ~NetClient() override;

    /** 开始连接；invite 为邀请码，name 为昵称 */
    void connectToHost(const QString &host, quint16 port, const QString &invite, const QString &name);

    /** 主动断开，不会自动重连 */
    void disconnectFromHost();

    State state() const { return m_state; }
    bool isReady() const { return m_state == State::Ready; }

    QString userId() const { return m_userId; }
    QString userName() const { return m_userName; }
    QString serverName() const { return m_serverName; }
    qint64 maxSeq() const { return m_maxSeq; }

    /** 文件服务（由 auth.ok 下发，未启用时为 0/空） */
    QString fileToken() const { return m_fileToken; }
    quint16 filePort() const { return m_filePort; }
    qint64 maxFileSize() const { return m_maxFileSize; }

    int pendingCount() const { return int(m_outbox.size()); }

    /** 发送文本消息；返回消息 id，未就绪或内容为空时返回空字符串 */
    QString sendMessage(const QString &to, const QString &text, const QString &replyTo = QString(),
                        const QString &via = QString(), const QJsonObject &card = QJsonObject());

    /** 发送文件消息（fileMeta 为上传接口返回的元数据） */
    QString sendFileMessage(const QString &to, const QJsonObject &fileMeta);

    /** 当前连接的主机名（用于配置文件服务） */
    QString host() const { return m_host; }

    /** 请求补拉 */
    void requestSync(const QString &channel, qint64 afterSeq, int limit = 0);

    /** 上报已读水位 */
    void sendReadMark(const QString &channel, qint64 seq);

    /** 正在输入提示 */
    void sendTyping(const QString &channel);

signals:
    void stateChanged(tychat::NetClient::State state);
    void ready();
    void authFailed(int code, const QString &message);
    void messageReceived(const tychat::Envelope &env);
    void messageAcked(const QString &clientId, qint64 seq);
    void syncChunk(const QString &channel, const QList<tychat::Envelope> &msgs, bool hasMore,
                   qint64 lastSeq);
    void presenceUpdated(const QJsonArray &users);
    void serverError(int code, const QString &message);
    void networkError(const QString &message);
    void reconnecting(int attempt, int delayMs);

private slots:
    void onConnected();
    void onReadyRead();
    void onDisconnected();
    void onSocketError(QAbstractSocket::SocketError err);
    void onHeartbeat();
    void onCheckAlive();
    void onConnectTimeout();
    void onReconnectTimeout();

private:
    void startHandshake();
    void sendEnvelope(const Envelope &env);
    void handleEnvelope(const Envelope &env);
    void setState(State s);
    void scheduleReconnect();
    void flushOutbox();
    void teardownSocket();
    void failConnection(const QString &reason);

    QTcpSocket *m_socket = nullptr;
    FrameCodec m_codec;
    State m_state = State::Idle;

    QTimer m_heartbeatTimer;
    QTimer m_aliveTimer;
    QTimer m_reconnectTimer;
    QTimer m_connectTimer;

    QString m_host;
    quint16 m_port = 0;
    QString m_invite;
    QString m_userName;
    QString m_userId;
    QString m_serverName;
    qint64 m_maxSeq = 0;

    QString m_fileToken;
    quint16 m_filePort = 0;
    qint64 m_maxFileSize = 0;

    qint64 m_lastFrameAt = 0;
    int m_backoffIndex = 0;
    int m_attempt = 0;
    bool m_manualClose = false;

    struct Pending
    {
        Envelope env;
        int attempts = 0;
    };
    QHash<QString, Pending> m_outbox;
};

} // namespace tychat
