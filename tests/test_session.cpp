// SessionStore 测试：排序、去重、未读、确认。

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QTimer>

#include <cstdio>

#include "core/NetClient.h"
#include "core/SessionStore.h"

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

static Message makeMsg(const QString &id, qint64 seq, const QString &sender,
                       const QString &text, bool mine = false)
{
    Message m;
    m.id = id;
    m.seq = seq;
    m.sender = sender;
    m.text = text;
    m.mine = mine;
    m.ts = 1000 + seq;
    return m;
}

// ---------------------------------------------------------------------------

static void testEnsureConversation()
{
    SessionStore store;
    store.ensureConversation(QStringLiteral("#general"), QStringLiteral("general"));
    CHECK(store.hasConversation(QStringLiteral("#general")));
    CHECK_EQ(store.conversationCount(), 1);

    // 重复 ensure 不增加数量，也不覆盖已有标题
    store.ensureConversation(QStringLiteral("#general"), QStringLiteral("别的名字"));
    CHECK_EQ(store.conversationCount(), 1);
    CHECK_EQ(store.conversation(QStringLiteral("#general"))->title, QStringLiteral("general"));
}

static void testConversationAddedSignal()
{
    SessionStore store;
    QString added;
    QObject::connect(&store, &SessionStore::conversationAdded,
                     [&](const QString &id) { added = id; });
    store.ensureConversation(QStringLiteral("#dev"), QStringLiteral("dev"));
    CHECK_EQ(added, QStringLiteral("#dev"));
}

static void testMessageSortedBySeq()
{
    SessionStore store;
    store.appendMessage(QStringLiteral("#g"), makeMsg(QStringLiteral("m3"), 3, QStringLiteral("u_a"), QStringLiteral("c")));
    store.appendMessage(QStringLiteral("#g"), makeMsg(QStringLiteral("m1"), 1, QStringLiteral("u_a"), QStringLiteral("a")));
    store.appendMessage(QStringLiteral("#g"), makeMsg(QStringLiteral("m2"), 2, QStringLiteral("u_a"), QStringLiteral("b")));

    const Conversation *c = store.conversation(QStringLiteral("#g"));
    CHECK(c != nullptr);
    CHECK_EQ(c->messages.size(), 3);
    if (c->messages.size() == 3) {
        CHECK_EQ(c->messages[0].text, QStringLiteral("a"));
        CHECK_EQ(c->messages[1].text, QStringLiteral("b"));
        CHECK_EQ(c->messages[2].text, QStringLiteral("c"));
        CHECK_EQ(c->lastSeq, qint64(3));
    }
}

static void testDuplicateIgnored()
{
    SessionStore store;
    CHECK(store.appendMessage(QStringLiteral("#g"), makeMsg(QStringLiteral("dup"), 1, QStringLiteral("u_a"), QStringLiteral("x"))));
    CHECK(!store.appendMessage(QStringLiteral("#g"), makeMsg(QStringLiteral("dup"), 1, QStringLiteral("u_a"), QStringLiteral("x"))));
    CHECK_EQ(store.conversation(QStringLiteral("#g"))->messages.size(), 1);
}

static void testUnreadCounting()
{
    SessionStore store;
    store.appendMessage(QStringLiteral("#g"), makeMsg(QStringLiteral("a"), 1, QStringLiteral("u_b"), QStringLiteral("1")));
    store.appendMessage(QStringLiteral("#g"), makeMsg(QStringLiteral("b"), 2, QStringLiteral("u_b"), QStringLiteral("2")));
    // 自己发的不计
    store.appendMessage(QStringLiteral("#g"), makeMsg(QStringLiteral("c"), 3, QStringLiteral("me"), QStringLiteral("3"), true));

    CHECK_EQ(store.unreadOf(QStringLiteral("#g")), 2);
    CHECK_EQ(store.totalUnread(), 2);
}

static void testMarkRead()
{
    SessionStore store;
    store.appendMessage(QStringLiteral("#g"), makeMsg(QStringLiteral("a"), 1, QStringLiteral("u_b"), QStringLiteral("1")));
    store.appendMessage(QStringLiteral("#g"), makeMsg(QStringLiteral("b"), 2, QStringLiteral("u_b"), QStringLiteral("2")));
    CHECK_EQ(store.unreadOf(QStringLiteral("#g")), 2);

    store.markRead(QStringLiteral("#g"));
    CHECK_EQ(store.unreadOf(QStringLiteral("#g")), 0);
    CHECK_EQ(store.totalUnread(), 0);

    // 水位已推进，后续 seq 更大的消息重新计未读
    store.appendMessage(QStringLiteral("#g"), makeMsg(QStringLiteral("c"), 3, QStringLiteral("u_b"), QStringLiteral("3")));
    CHECK_EQ(store.unreadOf(QStringLiteral("#g")), 1);

    // 重复 markRead 幂等
    store.markRead(QStringLiteral("#g"));
    CHECK_EQ(store.unreadOf(QStringLiteral("#g")), 0);
}

static void testPendingMessageAtEnd()
{
    SessionStore store;
    store.appendMessage(QStringLiteral("#g"), makeMsg(QStringLiteral("a"), 1, QStringLiteral("u_b"), QStringLiteral("已确认")));

    const Message local = store.appendLocal(QStringLiteral("#g"), QStringLiteral("local-1"), QStringLiteral("未确认"), QStringLiteral("me"));
    CHECK_EQ(local.status, Message::Status::Pending);
    CHECK_EQ(local.seq, qint64(0));

    const Conversation *c = store.conversation(QStringLiteral("#g"));
    CHECK_EQ(c->messages.size(), 2);
    if (c->messages.size() == 2) {
        CHECK_EQ(c->messages.last().text, QStringLiteral("未确认"));
        CHECK(c->messages.last().status == Message::Status::Pending);
    }
}

static void testConfirmMessage()
{
    SessionStore store;
    store.appendMessage(QStringLiteral("#g"), makeMsg(QStringLiteral("a"), 1, QStringLiteral("u_b"), QStringLiteral("已确认")));

    const Message local = store.appendLocal(QStringLiteral("#g"), QStringLiteral("local-1"), QStringLiteral("未确认"), QStringLiteral("me"));

    QString confirmedId;
    QObject::connect(&store, &SessionStore::messageConfirmed,
                     [&](const QString &, const QString &id, qint64) { confirmedId = id; });

    CHECK(store.confirmMessage(local.id, 2));
    CHECK_EQ(confirmedId, local.id);

    const Conversation *c = store.conversation(QStringLiteral("#g"));
    CHECK_EQ(c->messages.size(), 2);
    if (c->messages.size() == 2) {
        CHECK_EQ(c->messages[1].seq, qint64(2));
        CHECK(c->messages[1].status == Message::Status::Sent);
    }
    CHECK_EQ(c->lastSeq, qint64(2));
}

static void testConfirmUnknownId()
{
    SessionStore store;
    CHECK(!store.confirmMessage(QStringLiteral("nope"), 5));
}

static void testAppendLocalNotCountedAsUnread()
{
    SessionStore store;
    store.appendLocal(QStringLiteral("#g"), QStringLiteral("local-2"), QStringLiteral("hi"), QStringLiteral("me"));
    CHECK_EQ(store.unreadOf(QStringLiteral("#g")), 0);
}

static void testDmConversation()
{
    SessionStore store;
    const QString dm = Envelope::dmChannelId(QStringLiteral("u_a"), QStringLiteral("u_b"));
    store.ensureConversation(dm, QStringLiteral("私聊"), true, QStringLiteral("u_b"));
    CHECK(store.hasConversation(dm));
    CHECK(store.conversation(dm)->dm);

    store.appendMessage(dm, makeMsg(QStringLiteral("x"), 1, QStringLiteral("u_b"), QStringLiteral("hey")));
    CHECK_EQ(store.unreadOf(dm), 1);
}

static QJsonArray presenceOf(const QList<QPair<QString, QString>> &people)
{
    QJsonArray arr;
    for (const auto &p : people) {
        QJsonObject o;
        o.insert(QStringLiteral("id"), p.first);
        o.insert(QStringLiteral("name"), p.second);
        o.insert(QStringLiteral("online"), true);
        arr.append(o);
    }
    return arr;
}

static void testPresenceUpdatesDmTitle()
{
    SessionStore store;
    const QString dm = Envelope::dmChannelId(QStringLiteral("u_a"), QStringLiteral("u_b"));
    store.ensureConversation(dm, QStringLiteral("私聊"), true, QStringLiteral("u_b"));
    CHECK_EQ(store.conversation(dm)->title, QStringLiteral("私聊"));

    store.setPresence(presenceOf({{QStringLiteral("u_a"), QStringLiteral("甲")},
                                  {QStringLiteral("u_b"), QStringLiteral("乙")}}));

    CHECK_EQ(store.conversation(dm)->title, QStringLiteral("乙"));
    CHECK_EQ(store.userName(QStringLiteral("u_b")), QStringLiteral("乙"));
    CHECK(store.isOnline(QStringLiteral("u_a")));
    CHECK(!store.isOnline(QStringLiteral("u_zzz")));
    // 未知 id 回退成 id 本身
    CHECK_EQ(store.userName(QStringLiteral("u_unknown")), QStringLiteral("u_unknown"));
}

static void testEnsureDmWith()
{
    SessionStore store;
    store.setPresence(presenceOf({{QStringLiteral("u_b"), QStringLiteral("乙")}}));

    const QString ch = store.ensureDmWith(QStringLiteral("u_a"), QStringLiteral("u_b"));
    CHECK_EQ(ch, QStringLiteral("dm:u_a:u_b"));
    CHECK(store.hasConversation(ch));
    CHECK(store.conversation(ch)->dm);
    CHECK_EQ(store.conversation(ch)->title, QStringLiteral("乙"));
    CHECK_EQ(store.conversation(ch)->peerId, QStringLiteral("u_b"));

    // 幂等
    const QString again = store.ensureDmWith(QStringLiteral("u_a"), QStringLiteral("u_b"));
    CHECK_EQ(again, ch);
    CHECK_EQ(store.conversationCount(), 1);
}

// 入站消息过滤器（Inbound 插件管道的落库前钩子）
static void testInboundFilter()
{
    // 1) drop（不调用 next）：消息不落库
    {
        NetClient net;
        SessionStore store;
        store.bindTo(&net);
        store.setInboundFilter([](const Envelope &, std::function<void(const Envelope &)> next) {
            Q_UNUSED(next);
        });

        QJsonObject body;
        body.insert(QStringLiteral("text"), QStringLiteral("hi"));
        net.messageReceived(Envelope::make(QStringLiteral("chat.recv"), QStringLiteral("u_a"),
                                           QStringLiteral("#general"), body, 1));
        CHECK(!store.hasConversation(QStringLiteral("#general")));
    }

    // 2) pass（调用 next）：消息正常落库
    {
        NetClient net;
        SessionStore store;
        store.bindTo(&net);
        int called = 0;
        store.setInboundFilter(
            [&called](const Envelope &env, std::function<void(const Envelope &)> next) {
                ++called;
                next(env);
            });

        QJsonObject body;
        body.insert(QStringLiteral("text"), QStringLiteral("hi"));
        net.messageReceived(Envelope::make(QStringLiteral("chat.recv"), QStringLiteral("u_a"),
                                           QStringLiteral("#general"), body, 1));
        CHECK_EQ(called, 1);
        const Conversation *conv = store.conversation(QStringLiteral("#general"));
        CHECK(conv != nullptr);
        if (conv) {
            CHECK_EQ(conv->messages.size(), 1);
            if (!conv->messages.isEmpty())
                CHECK_EQ(conv->messages.at(0).text, QStringLiteral("hi"));
        }
    }

    // 3) replace：改 text 后落库的是改过的内容
    {
        NetClient net;
        SessionStore store;
        store.bindTo(&net);
        store.setInboundFilter([](const Envelope &env, std::function<void(const Envelope &)> next) {
            Envelope out = env;
            out.body.insert(QStringLiteral("text"), QStringLiteral("替换后"));
            next(out);
        });

        QJsonObject body;
        body.insert(QStringLiteral("text"), QStringLiteral("原始"));
        net.messageReceived(Envelope::make(QStringLiteral("chat.recv"), QStringLiteral("u_a"),
                                           QStringLiteral("#general"), body, 1));
        const Conversation *conv = store.conversation(QStringLiteral("#general"));
        CHECK(conv != nullptr);
        if (conv && !conv->messages.isEmpty()) {
            CHECK_EQ(conv->messages.at(0).text, QStringLiteral("替换后"));
        }
    }

    // 4) 异步过滤器：延迟调用 next 仍能落库
    {
        NetClient net;
        SessionStore store;
        store.bindTo(&net);
        store.setInboundFilter([](const Envelope &env, std::function<void(const Envelope &)> next) {
            QTimer::singleShot(0, [env, next] { next(env); });
        });

        QJsonObject body;
        body.insert(QStringLiteral("text"), QStringLiteral("async"));
        net.messageReceived(Envelope::make(QStringLiteral("chat.recv"), QStringLiteral("u_a"),
                                           QStringLiteral("#general"), body, 1));
        QCoreApplication::processEvents();

        const Conversation *conv = store.conversation(QStringLiteral("#general"));
        CHECK(conv != nullptr);
        if (conv) CHECK_EQ(conv->messages.size(), 1);
    }
}

static void testViaCrossEnd()
{
    QJsonObject body;
    body.insert(QStringLiteral("kind"), QStringLiteral("text"));
    body.insert(QStringLiteral("text"), QStringLiteral("代发"));

    Envelope env = Envelope::make(QStringLiteral("chat.recv"), QStringLiteral("u_a"),
                                  QStringLiteral("#g"), body, 7);
    env.via = QStringLiteral("hub");
    const QJsonObject json = env.toJson();
    CHECK_EQ(json.value(QStringLiteral("via")).toString(), QStringLiteral("hub"));

    bool ok = false;
    const Envelope back = Envelope::fromJson(json, &ok);
    CHECK(ok);
    CHECK_EQ(back.via, QStringLiteral("hub"));

    const Message m = Message::fromEnvelope(back, QStringLiteral("u_a"));
    CHECK_EQ(m.via, QStringLiteral("hub"));

    // 没有 via 时 toJson 不写该字段
    Envelope plain = Envelope::make(QStringLiteral("chat.recv"), QStringLiteral("u_a"),
                                    QStringLiteral("#g"), body, 8);
    CHECK(!plain.toJson().contains(QStringLiteral("via")));
}

int runSessionTests()
{
    testViaCrossEnd();
    testEnsureConversation();
    testConversationAddedSignal();
    testMessageSortedBySeq();
    testDuplicateIgnored();
    testUnreadCounting();
    testMarkRead();
    testPendingMessageAtEnd();
    testConfirmMessage();
    testConfirmUnknownId();
    testAppendLocalNotCountedAsUnread();
    testDmConversation();
    testPresenceUpdatesDmTitle();
    testEnsureDmWith();
    testInboundFilter();

    std::printf("[session] 通过 %d 项，失败 %d 项\n", g_pass, g_fail);
    return g_fail;
}
