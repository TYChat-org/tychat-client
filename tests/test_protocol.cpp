// TYChat 协议层测试。
// 不依赖 QtTest：直接用断言 + 退出码，避免额外模块依赖。

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include <cstdio>

#include "core/Envelope.h"
#include "core/FrameCodec.h"
#include "core/Protocol.h"

using namespace tychat;

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (cond) {                                                              \
            ++g_pass;                                                            \
        } else {                                                                 \
            ++g_fail;                                                            \
            std::fprintf(stderr, "FAIL  line %d : %s\n", __LINE__, #cond);       \
        }                                                                        \
    } while (0)

#define CHECK_EQ(actual, expected)                                               \
    do {                                                                         \
        const auto a_ = (actual);                                                \
        const auto e_ = (expected);                                              \
        if (a_ == e_) {                                                          \
            ++g_pass;                                                            \
        } else {                                                                 \
            ++g_fail;                                                            \
            std::fprintf(stderr, "FAIL  line %d : %s != %s\n", __LINE__, #actual, #expected); \
        }                                                                        \
    } while (0)

static Envelope sampleEnv()
{
    Envelope env = Envelope::make(QStringLiteral("chat.send"),
                                  QStringLiteral("u_alice"),
                                  QStringLiteral("#general"),
                                  QJsonObject{{QStringLiteral("kind"), QStringLiteral("text")},
                                              {QStringLiteral("text"), QStringLiteral("你好，内网")}});
    env.seq = 0;
    env.ts = 1765600000123LL;
    return env;
}

// ---------------------------------------------------------------------------

static void testRoundTrip()
{
    const Envelope env = sampleEnv();
    bool ok = false;
    const QByteArray frame = FrameCodec::encode(env, &ok);
    CHECK(ok);
    CHECK(frame.size() > 4);

    // 前 4 字节是大端长度
    const quint32 declared = (quint32(quint8(frame[0])) << 24) | (quint32(quint8(frame[1])) << 16) |
                             (quint32(quint8(frame[2])) << 8) | quint32(quint8(frame[3]));
    CHECK_EQ(qint64(declared), qint64(frame.size() - 4));

    FrameCodec codec;
    const QList<Envelope> got = codec.push(frame);
    CHECK_EQ(got.size(), 1);
    if (got.size() == 1) {
        CHECK_EQ(got[0].id, env.id);
        CHECK_EQ(got[0].type, env.type);
        CHECK_EQ(got[0].from, env.from);
        CHECK_EQ(got[0].to, env.to);
        CHECK_EQ(got[0].seq, env.seq);
        CHECK_EQ(got[0].ts, env.ts);
        CHECK_EQ(got[0].body.value(QStringLiteral("text")).toString(), QStringLiteral("你好，内网"));
    }
    CHECK(codec.error() == FrameCodec::Error::None);
    CHECK_EQ(codec.pendingBytes(), 0);
}

static void testStickyPackets()
{
    const Envelope a = Envelope::make(QStringLiteral("ping"));
    const Envelope b = Envelope::make(QStringLiteral("pong"));
    const Envelope c = Envelope::make(QStringLiteral("typing"));

    QByteArray blob;
    blob += FrameCodec::encode(a);
    blob += FrameCodec::encode(b);
    blob += FrameCodec::encode(c);

    FrameCodec codec;
    const QList<Envelope> got = codec.push(blob);
    CHECK_EQ(got.size(), 3);
    if (got.size() == 3) {
        CHECK_EQ(got[0].type, QStringLiteral("ping"));
        CHECK_EQ(got[1].type, QStringLiteral("pong"));
        CHECK_EQ(got[2].type, QStringLiteral("typing"));
    }
}

static void testPartialFrame()
{
    const QByteArray frame = FrameCodec::encode(sampleEnv());
    const int cut = frame.size() / 2;

    FrameCodec codec;
    CHECK_EQ(codec.push(frame.left(cut)).size(), 0);
    CHECK_EQ(codec.push(frame.mid(cut)).size(), 1);
}

static void testByteByByte()
{
    const QByteArray frame = FrameCodec::encode(sampleEnv());
    FrameCodec codec;
    int total = 0;
    for (int i = 0; i < frame.size(); ++i) {
        total += codec.push(frame.mid(i, 1)).size();
    }
    CHECK_EQ(total, 1);
    CHECK(codec.error() == FrameCodec::Error::None);
}

static void testZeroLength()
{
    FrameCodec codec;
    const QByteArray bad(4, '\0');
    CHECK_EQ(codec.push(bad).size(), 0);
    CHECK(codec.error() == FrameCodec::Error::BadFrame);
}

static void testTooLarge()
{
    QByteArray head(4, '\0');
    const quint32 n = quint32(proto::kMaxFrameSize) + 1;
    head[0] = char((n >> 24) & 0xff);
    head[1] = char((n >> 16) & 0xff);
    head[2] = char((n >> 8) & 0xff);
    head[3] = char(n & 0xff);

    FrameCodec codec;
    CHECK_EQ(codec.push(head).size(), 0);
    CHECK(codec.error() == FrameCodec::Error::TooLarge);
}

static void testBadJson()
{
    const QByteArray payload = "{not json";
    QByteArray frame;
    frame.resize(4);
    const quint32 n = quint32(payload.size());
    frame[0] = char((n >> 24) & 0xff);
    frame[1] = char((n >> 16) & 0xff);
    frame[2] = char((n >> 8) & 0xff);
    frame[3] = char(n & 0xff);
    frame += payload;

    FrameCodec codec;
    CHECK_EQ(codec.push(frame).size(), 0);
    CHECK(codec.error() == FrameCodec::Error::BadFrame);
}

static void testJsonArrayRejected()
{
    const QByteArray payload = "[1,2,3]";
    QByteArray frame;
    frame.resize(4);
    const quint32 n = quint32(payload.size());
    frame[0] = char((n >> 24) & 0xff);
    frame[1] = char((n >> 16) & 0xff);
    frame[2] = char((n >> 8) & 0xff);
    frame[3] = char(n & 0xff);
    frame += payload;

    FrameCodec codec;
    CHECK_EQ(codec.push(frame).size(), 0);
    CHECK(codec.error() == FrameCodec::Error::BadFrame);
}

static void testReset()
{
    const QByteArray frame = FrameCodec::encode(sampleEnv());
    FrameCodec codec;
    codec.push(frame.left(3));
    CHECK(codec.pendingBytes() > 0);
    codec.reset();
    CHECK_EQ(codec.pendingBytes(), 0);
    CHECK(codec.error() == FrameCodec::Error::None);
}

static void testUuidFormat()
{
    const QString id = Envelope::newId();
    CHECK_EQ(id.size(), 36);
    CHECK_EQ(id[8], QChar('-'));
    CHECK_EQ(id[13], QChar('-'));
    CHECK_EQ(id[18], QChar('-'));
    CHECK_EQ(id[23], QChar('-'));
    CHECK_EQ(id[14], QChar('7')); // version 位

    const QChar variant = id[19];
    CHECK(variant == QChar('8') || variant == QChar('9') || variant == QChar('a') ||
          variant == QChar('b'));
}

static void testUuidUnique()
{
    QSet<QString> set;
    for (int i = 0; i < 5000; ++i) set.insert(Envelope::newId());
    CHECK_EQ(set.size(), 5000);
}

static void testTargets()
{
    CHECK(Envelope::isChannelTarget(QStringLiteral("#general")));
    CHECK(!Envelope::isChannelTarget(QStringLiteral("u_abc")));
    CHECK(Envelope::isUserTarget(QStringLiteral("u_abc")));
    CHECK(!Envelope::isUserTarget(QStringLiteral("#general")));
    CHECK(!Envelope::isChannelTarget(QString()));
}

static void testDmChannel()
{
    const QString ab = Envelope::dmChannelId(QStringLiteral("u_a"), QStringLiteral("u_b"));
    const QString ba = Envelope::dmChannelId(QStringLiteral("u_b"), QStringLiteral("u_a"));
    CHECK_EQ(ab, ba);
    CHECK_EQ(ab, QStringLiteral("dm:u_a:u_b"));
}

static void testDisplayName()
{
    CHECK_EQ(Envelope::displayNameOf(QStringLiteral("#general")), QStringLiteral("general"));
    CHECK_EQ(Envelope::displayNameOf(QStringLiteral("dm:u_a:u_b")), QStringLiteral("私聊"));
}

static void testReplyTo()
{
    Envelope env = sampleEnv();
    env.replyTo = QStringLiteral("orig-1");
    bool ok = false;
    const QByteArray frame = FrameCodec::encode(env, &ok);
    CHECK(ok);

    FrameCodec codec;
    const QList<Envelope> got = codec.push(frame);
    CHECK_EQ(got.size(), 1);
    if (!got.isEmpty()) CHECK_EQ(got[0].replyTo, QStringLiteral("orig-1"));
}

static void testLargeMessage()
{
    Envelope env = sampleEnv();
    env.body.insert(QStringLiteral("text"), QString(proto::kMaxTextLen, QChar('a')));
    bool ok = false;
    const QByteArray frame = FrameCodec::encode(env, &ok);
    CHECK(ok);

    FrameCodec codec;
    CHECK_EQ(codec.push(frame).size(), 1);
}

static void testInvalidEnvelope()
{
    // 缺 id
    QJsonObject obj{
        {QStringLiteral("type"), QStringLiteral("ping")},
        {QStringLiteral("ts"), 1.0},
        {QStringLiteral("seq"), 0.0},
        {QStringLiteral("from"), QString()},
        {QStringLiteral("to"), QString()},
        {QStringLiteral("body"), QJsonObject()},
    };
    bool ok = true;
    Envelope::fromJson(obj, &ok);
    CHECK(!ok);

    // seq 为负
    obj.insert(QStringLiteral("id"), QStringLiteral("x"));
    obj.insert(QStringLiteral("seq"), -1.0);
    ok = true;
    Envelope::fromJson(obj, &ok);
    CHECK(!ok);
}

int runProtocolTests()
{
    testRoundTrip();
    testStickyPackets();
    testPartialFrame();
    testByteByByte();
    testZeroLength();
    testTooLarge();
    testBadJson();
    testJsonArrayRejected();
    testReset();
    testUuidFormat();
    testUuidUnique();
    testTargets();
    testDmChannel();
    testDisplayName();
    testReplyTo();
    testLargeMessage();
    testInvalidEnvelope();

    std::printf("[protocol] 通过 %d 项，失败 %d 项\n", g_pass, g_fail);
    return g_fail;
}
