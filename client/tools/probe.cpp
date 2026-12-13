// tychat-probe：连通性探测工具。
//
// 用途：
//   - 验证 Hub 是否可达、握手是否正常
//   - 打印收发过程，便于排错
//
// 示例：
//   tychat-probe --host 127.0.0.1 --port 8418 --invite ABC123 --send "hello"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDateTime>
#include <QThread>
#include <QTimer>

#include <cstdarg>
#include <cstdio>

#include "core/NetClient.h"
#include "core/Protocol.h"

using namespace tychat;

static void say(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(stderr, fmt, ap);
    va_end(ap);
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

static const char *stateName(NetClient::State s)
{
    switch (s) {
    case NetClient::State::Idle: return "空闲";
    case NetClient::State::Connecting: return "连接中";
    case NetClient::State::Handshaking: return "握手中";
    case NetClient::State::Authenticating: return "鉴权中";
    case NetClient::State::Ready: return "就绪";
    case NetClient::State::Reconnecting: return "重连中";
    case NetClient::State::Closed: return "已关闭";
    }
    return "?";
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("tychat-probe"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.1.0"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("TYChat 连通性探测"));
    parser.addHelpOption();
    parser.addVersionOption();

    // 注意：必须用 QStringList 明确短名+长名，否则 {“H”,“host”} 会被当成 (name, description)
    auto opt = [](const QString &shortName, const QString &longName, const QString &desc,
                  const QString &def = QString()) {
        return QCommandLineOption(QStringList{shortName, longName}, desc,
                                  longName, def);
    };

    parser.addOption(opt(QStringLiteral("H"), QStringLiteral("host"), QStringLiteral("服务器地址"),
                         QStringLiteral("127.0.0.1")));
    parser.addOption(opt(QStringLiteral("p"), QStringLiteral("port"), QStringLiteral("端口"),
                         QString::number(proto::kDefaultPort)));
    parser.addOption(opt(QStringLiteral("i"), QStringLiteral("invite"), QStringLiteral("邀请码")));
    parser.addOption(opt(QStringLiteral("n"), QStringLiteral("name"), QStringLiteral("昵称"),
                         QStringLiteral("probe")));
    parser.addOption(opt(QStringLiteral("s"), QStringLiteral("send"), QStringLiteral("发送一条消息到 #general")));
    parser.addOption(opt(QStringLiteral("t"), QStringLiteral("timeout"), QStringLiteral("超时毫秒"),
                         QStringLiteral("8000")));
    parser.process(app);

    const QString host = parser.value(QStringLiteral("host"));
    const quint16 port = quint16(parser.value(QStringLiteral("port")).toUShort());
    const QString invite = parser.value(QStringLiteral("invite"));
    const QString name = parser.value(QStringLiteral("name"));
    const QString sendText = parser.value(QStringLiteral("send"));
    const int timeoutMs = parser.value(QStringLiteral("timeout")).toInt();

    if (invite.isEmpty()) {
        say("错误：必须提供 --invite 邀请码");
        return 64;
    }

    NetClient net;
    int exitCode = 0;
    QString sentId;

    QObject::connect(&net, &NetClient::stateChanged, [](NetClient::State s) {
        say("  状态 -> %s", stateName(s));
    });

    QObject::connect(&net, &NetClient::ready, [&] {
        say("✓ 登录成功: user_id=%s name=%s server=%s",
            qPrintable(net.userId()), qPrintable(net.userName()), qPrintable(net.serverName()));

        if (!sendText.isEmpty()) {
            sentId = net.sendMessage(QStringLiteral("#general"), sendText);
            if (sentId.isEmpty()) {
                say("✗ 发送失败：连接未就绪");
                exitCode = 4;
                QCoreApplication::quit();
                return;
            }
            say("→ 已发送 id=%s text=%s", qPrintable(sentId), qPrintable(sendText));
        } else {
            say("→ 请求补拉 #general");
            net.requestSync(QStringLiteral("#general"), 0);
        }
    });

    QObject::connect(&net, &NetClient::messageAcked, [&](const QString &id, qint64 seq) {
        say("✓ 服务端确认 ack: id=%s seq=%lld", qPrintable(id), (long long)seq);
        QTimer::singleShot(150, &app, &QCoreApplication::quit);
    });

    QObject::connect(&net, &NetClient::messageReceived, [](const Envelope &env) {
        say("← 收到消息 seq=%lld from=%s: %s", (long long)env.seq, qPrintable(env.from),
            qPrintable(env.body.value(QStringLiteral("text")).toString()));
    });

    QObject::connect(&net, &NetClient::syncChunk,
                     [&](const QString &channel, const QList<Envelope> &msgs, bool hasMore,
                         qint64 lastSeq) {
                         say("✓ 补拉 %s: %d 条, has_more=%s, last_seq=%lld", qPrintable(channel),
                             int(msgs.size()), hasMore ? "true" : "false", (long long)lastSeq);
                         for (const Envelope &m : msgs) {
                             say("   [%lld] %s: %s", (long long)m.seq, qPrintable(m.from),
                                 qPrintable(m.body.value(QStringLiteral("text")).toString()));
                         }
                         QTimer::singleShot(150, &app, &QCoreApplication::quit);
                     });

    QObject::connect(&net, &NetClient::authFailed, [&](int code, const QString &message) {
        say("✗ 鉴权失败 code=%d message=%s", code, qPrintable(message));
        exitCode = 2;
        QCoreApplication::quit();
    });

    QObject::connect(&net, &NetClient::reconnecting, [](int attempt, int delayMs) {
        say("  第 %d 次重连，%d ms 后重试", attempt, delayMs);
    });

    QObject::connect(&net, &NetClient::networkError, [](const QString &message) {
        say("! 网络: %s", qPrintable(message));
    });

    say("连接 %s:%d ...", qPrintable(host), int(port));
    net.connectToHost(host, port, invite, name);

    QTimer::singleShot(timeoutMs, &app, [&] {
        say("✗ 超时（%d ms）未完成", timeoutMs);
        exitCode = 3;
        QCoreApplication::quit();
    });

    app.exec();

    if (exitCode == 0 && sentId.isEmpty()) {
        // 只做发现/登录也算成功
        say("✓ 探测完成");
    }
    return exitCode;
}
