#pragma once

#include <functional>

#include <QHash>
#include <QJsonArray>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include "core/Envelope.h"

namespace tychat {

class NetClient;

/** 文件消息的附件信息 */
struct FileAttachment
{
    QString id;
    QString name;
    QString mime;
    QString sha256;
    qint64 size = 0;

    bool isValid() const { return !id.isEmpty(); }
};

/** 一条消息（UI 视角） */
struct Message
{
    enum class Status { Pending, Sent, Failed };

    QString id;
    QString sender;
    QString text;
    QString replyTo;

    /** 只读消息卡片（env.body.card，可选；见 protocol/docs/plugin-api.md §5） */
    QJsonObject card;
    /** 渲染装饰（env.body.decor：badges/fold/linkPreview，可选；见 plugin-api §5） */
    QJsonObject decor;

    /** 代发标记：非空表示这条消息由该插件以用户身份发出（显示「由 XX 插件代发」） */
    QString via;

    qint64 seq = 0;
    qint64 ts = 0;
    bool mine = false;
    Status status = Status::Sent;

    FileAttachment file;   // kind=file 时有效
    bool isFile() const { return file.isValid(); }

    /** 从协议信封构造；selfId 用于判断 mine */
    static Message fromEnvelope(const Envelope &env, const QString &selfId);
};

/** 一个会话（频道或私聊） */
struct Conversation
{
    QString id;        // "#general" 或 "dm:u_a:u_b"
    QString title;     // 显示名
    bool dm = false;
    QString peerId;    // 私聊对端
    qint64 lastSeq = 0;
    qint64 lastReadSeq = 0;
    int unread = 0;
    QVector<Message> messages;

    QSet<QString> ids; // 去重用

    /** 最后一条消息（可能为空） */
    const Message *lastMessage() const { return messages.isEmpty() ? nullptr : &messages.last(); }
};

/**
 * 会话与消息的数据模型。
 *
 * 规则：
 *  - 消息按 id 去重，按 seq 升序排列；未确认（seq=0）的消息排在末尾
 *  - 自己发的消息不计未读
 *  - markRead 把 unread 清零并把水位推到该会话最大 seq
 */
class SessionStore : public QObject
{
    Q_OBJECT

public:
    explicit SessionStore(QObject *parent = nullptr);
    ~SessionStore() override;

    /** 自动连接 NetClient 的信号 */
    void bindTo(NetClient *net);

    /** 确保会话存在，不覆盖已有标题 */
    Conversation &ensureConversation(const QString &id, const QString &title, bool dm = false,
                                     const QString &peerId = QString());

    bool hasConversation(const QString &id) const;
    const Conversation *conversation(const QString &id) const;
    Conversation *conversation(const QString &id);

    QStringList conversationIds() const { return m_order; }
    int conversationCount() const { return int(m_order.size()); }

    /**
     * 追加一条消息。
     * @returns 是否新增（重复 id 返回 false）
     */
    bool appendMessage(const QString &channel, const Message &msg);

    /** 补拉批次：按 seq 排序后逐条追加 */
    int appendBatch(const QString &channel, const QList<Envelope> &msgs, const QString &selfId);

    /** 本地乐观插入自己发的消息（Pending）；id 由 NetClient 生成以保证 ack 能对上 */
    Message appendLocal(const QString &channel, const QString &id, const QString &text,
                        const QString &selfId, const QString &replyTo = QString(),
                        const QString &via = QString(), const QJsonObject &card = QJsonObject());

    /** 收到 ack：把 pending 消息置为 Sent 并写入权威 seq */
    bool confirmMessage(const QString &clientId, qint64 seq);

    /** 标记已读，返回新的未读数（0） */
    void markRead(const QString &channel);

    int unreadOf(const QString &channel) const;
    int totalUnread() const;

    /** 用 presence 广播更新用户昵称表与在线集合，并刷新私聊标题 */
    void setPresence(const QJsonArray &users);

    QString userName(const QString &id) const;
    bool isOnline(const QString &id) const;

    /** 确保某人与自己的私聊会话存在，返回频道 ID */
    QString ensureDmWith(const QString &selfId, const QString &peerId);

    void clear();

    /**
     * 入站消息过滤器：在消息写入会话前调用（用于 Inbound 插件管道）。
     * 回调里调用 next(env) 才继续落库；不调用即视为丢弃。
     * 过滤器内部可异步（如等插件管道回包）。
     */
    using InboundFilter =
        std::function<void(const Envelope &env, std::function<void(const Envelope &)> next)>;
    void setInboundFilter(InboundFilter filter);

signals:
    void conversationAdded(const QString &id);
    void conversationUpdated(const QString &id);
    void messageAppended(const QString &channel, const tychat::Message &msg);
    void messageConfirmed(const QString &channel, const QString &id, qint64 seq);
    void unreadChanged(const QString &channel, int unread);

private:
    void insertSorted(Conversation &conv, const Message &msg);

    QHash<QString, Conversation> m_convs;
    QStringList m_order;
    QString m_selfId;

    QHash<QString, QString> m_userNames; // id -> 昵称
    QSet<QString> m_online;             // 在线用户 id

    InboundFilter m_inboundFilter;
};

} // namespace tychat
