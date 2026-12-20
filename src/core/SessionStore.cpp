#include "core/SessionStore.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>

#include <algorithm>
#include <limits>

#include "core/NetClient.h"
#include "core/Protocol.h"

namespace tychat {

namespace {

/** 未确认消息的排序键：排在所有已确认消息之后 */
constexpr qint64 kPendingSortKey = std::numeric_limits<qint64>::max();

qint64 sortKeyOf(const Message &m)
{
    return m.seq > 0 ? m.seq : kPendingSortKey;
}

} // namespace

// ---------------------------------------------------------------------------
// Message
// ---------------------------------------------------------------------------

Message Message::fromEnvelope(const Envelope &env, const QString &selfId)
{
    Message m;
    m.id = env.id;
    m.sender = env.from;
    m.seq = env.seq;
    m.ts = env.ts;
    m.replyTo = env.replyTo;
    m.via = env.via;
    m.card = env.body.value(QStringLiteral("card")).toObject();
    m.decor = env.body.value(QStringLiteral("decor")).toObject();
    m.mine = (!selfId.isEmpty() && env.from == selfId);
    m.status = Status::Sent;

    const QString kind = env.body.value(QStringLiteral("kind")).toString();

    if (kind == QLatin1String("file")) {
        const QJsonObject f = env.body.value(QStringLiteral("file")).toObject();
        m.file.id = f.value(QStringLiteral("id")).toString();
        m.file.name = f.value(QStringLiteral("name")).toString();
        m.file.mime = f.value(QStringLiteral("mime")).toString();
        m.file.sha256 = f.value(QStringLiteral("sha256")).toString();
        m.file.size = f.value(QStringLiteral("size")).toInteger(0);
        m.text = m.file.name;   // 文本位置显示文件名，便于搜索与预览
    } else {
        m.text = env.body.value(QStringLiteral("text")).toString();
    }
    return m;
}

// ---------------------------------------------------------------------------
// SessionStore
// ---------------------------------------------------------------------------

SessionStore::SessionStore(QObject *parent)
    : QObject(parent)
{
}

SessionStore::~SessionStore() = default;

void SessionStore::bindTo(NetClient *net)
{
    if (!net) return;

    connect(net, &NetClient::ready, this, [this, net] {
        m_selfId = net->userId();
        // 登录后把 #general 之类的基础频道建出来
        const QJsonArray channels = net->property("channels").toJsonArray();
        if (!channels.isEmpty()) {
            for (const QJsonValue &v : channels) {
                const QJsonObject o = v.toObject();
                const QString id = o.value(QStringLiteral("id")).toString();
                if (id.isEmpty()) continue;
                const QString name = o.value(QStringLiteral("name")).toString();
                const QString kind = o.value(QStringLiteral("kind")).toString();
                ensureConversation(id, name.isEmpty() ? Envelope::displayNameOf(id) : name,
                                   kind == QLatin1String("dm"));
            }
        }
        if (!hasConversation(QStringLiteral("#general"))) {
            ensureConversation(QStringLiteral("#general"), QStringLiteral("general"));
        }
    });

    connect(net, &NetClient::messageReceived, this, [this](const Envelope &env) {
        if (m_inboundFilter) {
            // 入站管道：落库前经插件处理（可异步）；只有调用 next 才继续落库
            m_inboundFilter(env, [this](const Envelope &filtered) {
                appendMessage(filtered.to, Message::fromEnvelope(filtered, m_selfId));
            });
            return;
        }
        appendMessage(env.to, Message::fromEnvelope(env, m_selfId));
    });

    connect(net, &NetClient::messageAcked, this,
            [this](const QString &clientId, qint64 seq) { confirmMessage(clientId, seq); });

    connect(net, &NetClient::syncChunk, this,
            [this](const QString &channel, const QList<Envelope> &msgs, bool, qint64) {
                appendBatch(channel, msgs, m_selfId);
            });

    connect(net, &NetClient::presenceUpdated, this, &SessionStore::setPresence);
}

void SessionStore::setInboundFilter(InboundFilter filter)
{
    m_inboundFilter = std::move(filter);
}

Conversation &SessionStore::ensureConversation(const QString &id, const QString &title, bool dm,
                                               const QString &peerId)
{
    auto it = m_convs.find(id);
    if (it != m_convs.end()) {
        if (it->title.isEmpty() && !title.isEmpty()) it->title = title;
        if (!peerId.isEmpty() && it->peerId.isEmpty()) it->peerId = peerId;
        return *it;
    }

    Conversation conv;
    conv.id = id;
    conv.title = title.isEmpty() ? Envelope::displayNameOf(id) : title;
    conv.dm = dm;
    conv.peerId = peerId;

    m_convs.insert(id, conv);
    m_order.append(id);

    emit conversationAdded(id);
    return m_convs[id];
}

bool SessionStore::hasConversation(const QString &id) const
{
    return m_convs.contains(id);
}

const Conversation *SessionStore::conversation(const QString &id) const
{
    auto it = m_convs.constFind(id);
    return it == m_convs.constEnd() ? nullptr : &it.value();
}

Conversation *SessionStore::conversation(const QString &id)
{
    auto it = m_convs.find(id);
    return it == m_convs.end() ? nullptr : &it.value();
}

void SessionStore::insertSorted(Conversation &conv, const Message &msg)
{
    const qint64 key = sortKeyOf(msg);

    auto it = std::lower_bound(conv.messages.begin(), conv.messages.end(), key,
                               [](const Message &m, qint64 k) { return sortKeyOf(m) < k; });
    conv.messages.insert(int(it - conv.messages.begin()), msg);
}

bool SessionStore::appendMessage(const QString &channel, const Message &msg)
{
    if (msg.id.isEmpty()) return false;

    Conversation &conv = ensureConversation(channel, Envelope::displayNameOf(channel),
                                            channel.startsWith(QLatin1String("dm:")));

    if (conv.ids.contains(msg.id)) return false;
    conv.ids.insert(msg.id);

    insertSorted(conv, msg);

    conv.lastSeq = qMax(conv.lastSeq, msg.seq);

    if (!msg.mine && msg.seq > conv.lastReadSeq) {
        conv.unread++;
        emit unreadChanged(channel, conv.unread);
    }

    emit messageAppended(channel, msg);
    emit conversationUpdated(channel);
    return true;
}

int SessionStore::appendBatch(const QString &channel, const QList<Envelope> &msgs,
                              const QString &selfId)
{
    int added = 0;
    for (const Envelope &env : msgs) {
        if (appendMessage(channel, Message::fromEnvelope(env, selfId))) ++added;
    }
    return added;
}

Message SessionStore::appendLocal(const QString &channel, const QString &id, const QString &text,
                                  const QString &selfId, const QString &replyTo,
                                  const QString &via, const QJsonObject &card)
{
    Message m;
    m.id = id.isEmpty() ? Envelope::newId() : id;
    m.sender = selfId;
    m.text = text;
    m.replyTo = replyTo;
    m.via = via;
    m.card = card;
    m.ts = QDateTime::currentMSecsSinceEpoch();
    m.seq = 0;
    m.mine = true;
    m.status = Message::Status::Pending;

    Conversation &conv = ensureConversation(channel, Envelope::displayNameOf(channel),
                                            channel.startsWith(QLatin1String("dm:")));
    if (!conv.ids.contains(m.id)) {
        conv.ids.insert(m.id);
        insertSorted(conv, m);
        emit messageAppended(channel, m);
        emit conversationUpdated(channel);
    }
    return m;
}

bool SessionStore::confirmMessage(const QString &clientId, qint64 seq)
{
    for (auto convIt = m_convs.begin(); convIt != m_convs.end(); ++convIt) {
        Conversation &conv = convIt.value();
        if (!conv.ids.contains(clientId)) continue;

        for (int i = 0; i < conv.messages.size(); ++i) {
            Message &m = conv.messages[i];
            if (m.id != clientId) continue;

            m.seq = seq;
            m.status = Message::Status::Sent;

            // seq 从 0 变成真实值后需要重新排序（原位置在末尾）
            conv.messages.remove(i);
            insertSorted(conv, m);

            conv.lastSeq = qMax(conv.lastSeq, seq);

            emit messageConfirmed(conv.id, clientId, seq);
            emit conversationUpdated(conv.id);
            return true;
        }
    }
    return false;
}

void SessionStore::markRead(const QString &channel)
{
    auto it = m_convs.find(channel);
    if (it == m_convs.end()) return;

    Conversation &conv = it.value();
    conv.lastReadSeq = qMax(conv.lastReadSeq, conv.lastSeq);
    if (conv.unread != 0) {
        conv.unread = 0;
        emit unreadChanged(channel, 0);
        emit conversationUpdated(channel);
    }
}

int SessionStore::unreadOf(const QString &channel) const
{
    auto it = m_convs.constFind(channel);
    return it == m_convs.constEnd() ? 0 : it->unread;
}

int SessionStore::totalUnread() const
{
    int n = 0;
    for (auto it = m_convs.constBegin(); it != m_convs.constEnd(); ++it) n += it->unread;
    return n;
}

void SessionStore::setPresence(const QJsonArray &users)
{
    m_online.clear();

    for (const QJsonValue &v : users) {
        if (!v.isObject()) continue;
        const QJsonObject o = v.toObject();

        const QString id = o.value(QStringLiteral("id")).toString();
        if (id.isEmpty()) continue;

        const QString name = o.value(QStringLiteral("name")).toString();
        if (!name.isEmpty()) m_userNames.insert(id, name);

        if (o.value(QStringLiteral("online")).toBool(true)) m_online.insert(id);
    }

    // 私聊标题可能之前是占位「私聊」，知道昵称后补上
    for (auto it = m_convs.begin(); it != m_convs.end(); ++it) {
        Conversation &conv = it.value();
        if (!conv.dm || conv.peerId.isEmpty()) continue;

        const QString name = m_userNames.value(conv.peerId);
        if (!name.isEmpty() && conv.title != name) {
            conv.title = name;
            emit conversationUpdated(it.key());
        }
    }
}

QString SessionStore::userName(const QString &id) const
{
    return m_userNames.value(id, id);
}

bool SessionStore::isOnline(const QString &id) const
{
    return m_online.contains(id);
}

QString SessionStore::ensureDmWith(const QString &selfId, const QString &peerId)
{
    const QString channel = Envelope::dmChannelId(selfId, peerId);
    ensureConversation(channel, userName(peerId), true, peerId);
    return channel;
}

void SessionStore::clear()
{
    m_convs.clear();
    m_order.clear();
    m_selfId.clear();
}

} // namespace tychat
