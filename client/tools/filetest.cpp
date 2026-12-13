// tychat-filetest：文件传输端到端验证工具。
//
// 用途：
//   - 对真实 Hub 验证登录 → 拿 file_token → HTTP 上传 → 下载 → SHA-256 校验
//   - 不需要打开 GUI，可在 CI / 部署验收脚本里直接跑
//
// 示例：
//   tychat-filetest --host 127.0.0.1 --port 8418 --invite ABC123 --size 65536

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QTimer>

#include <cstdarg>
#include <cstdio>

#include "core/FileClient.h"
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

static QByteArray sha256Of(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash h(QCryptographicHash::Sha256);
    if (!h.addData(&f)) return {};
    return h.result();
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("tychat-filetest"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.1.0"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("TYChat 文件传输端到端验证"));
    parser.addHelpOption();
    parser.addVersionOption();

    auto opt = [](const QString &shortName, const QString &longName, const QString &desc,
                  const QString &def = QString()) {
        return QCommandLineOption(QStringList{shortName, longName}, desc, longName, def);
    };

    parser.addOption(opt(QStringLiteral("H"), QStringLiteral("host"), QStringLiteral("服务器地址"),
                         QStringLiteral("127.0.0.1")));
    parser.addOption(opt(QStringLiteral("p"), QStringLiteral("port"), QStringLiteral("端口"),
                         QString::number(proto::kDefaultPort)));
    parser.addOption(opt(QStringLiteral("i"), QStringLiteral("invite"), QStringLiteral("邀请码")));
    parser.addOption(opt(QStringLiteral("n"), QStringLiteral("name"), QStringLiteral("昵称"),
                         QStringLiteral("filetest")));
    parser.addOption(opt(QStringLiteral("s"), QStringLiteral("size"), QStringLiteral("测试文件字节数"),
                         QStringLiteral("65536")));
    parser.addOption(opt(QStringLiteral("d"), QStringLiteral("tmp"), QStringLiteral("临时目录（需可写）")));
    parser.addOption(opt(QStringLiteral("t"), QStringLiteral("timeout"), QStringLiteral("总超时毫秒"),
                         QStringLiteral("20000")));
    parser.process(app);

    const QString host = parser.value(QStringLiteral("host"));
    const quint16 port = quint16(parser.value(QStringLiteral("port")).toUShort());
    const QString invite = parser.value(QStringLiteral("invite"));
    const QString name = parser.value(QStringLiteral("name"));
    const qint64 size = parser.value(QStringLiteral("size")).toLongLong();
    const QString tmpOpt = parser.value(QStringLiteral("tmp"));
    const int timeoutMs = parser.value(QStringLiteral("timeout")).toInt();

    if (invite.isEmpty()) {
        say("错误：必须提供 --invite 邀请码");
        return 64;
    }
    if (size <= 0 || size > 64 * 1024 * 1024) {
        say("错误：--size 需在 1..67108864 之间");
        return 64;
    }

    // 临时目录：优先 --tmp，否则系统 temp；系统 temp 不可写时给出明确提示
    const QString tmpBase = tmpOpt.isEmpty() ? QDir::tempPath() : tmpOpt;
    {
        QDir().mkpath(tmpBase);
        QFile probe(tmpBase + QStringLiteral("/.tychat-write-test"));
        if (!probe.open(QIODevice::WriteOnly)) {
            say("错误：临时目录不可写: %s（用 --tmp 指定可写目录）", qPrintable(tmpBase));
            return 65;
        }
        probe.close();
        QFile::remove(tmpBase + QStringLiteral("/.tychat-write-test"));
    }

    QTemporaryDir tmp(QDir(tmpBase).absoluteFilePath(QStringLiteral("tychat-filetest-XXXXXX")));
    if (!tmp.isValid()) {
        say("错误：无法创建临时目录（%s）", qPrintable(tmpBase));
        return 65;
    }

    // 生成测试文件
    const QString srcPath = tmp.filePath(QStringLiteral("upload.bin"));
    const QString dstPath = tmp.filePath(QStringLiteral("download.bin"));
    {
        QFile f(srcPath);
        if (!f.open(QIODevice::WriteOnly)) {
            say("错误：无法写入 %s", qPrintable(srcPath));
            return 65;
        }
        QByteArray buf;
        buf.resize(64 * 1024);
        qint64 left = size;
        while (left > 0) {
            const int chunk = int(qMin<qint64>(left, buf.size()));
            for (int i = 0; i < chunk; ++i) buf[i] = char(QRandomGenerator::global()->bounded(256));
            if (f.write(buf.constData(), chunk) != chunk) {
                say("错误：写测试文件失败");
                return 65;
            }
            left -= chunk;
        }
        f.close();
    }

    const QByteArray srcSha = sha256Of(srcPath);
    say("测试文件 %s (%lld 字节) sha256=%s", qPrintable(srcPath), (long long)size,
        qPrintable(QString::fromLatin1(srcSha.toHex())));

    NetClient net;
    FileClient files;
    int exitCode = 0;
    bool finished = false;
    QString uploadedId;

    auto fail = [&](const QString &why) {
        if (finished) return;
        finished = true;
        say("✗ %s", qPrintable(why));
        exitCode = 1;
        QCoreApplication::quit();
    };

    auto finish = [&] {
        if (finished) return;
        finished = true;
        QCoreApplication::quit();
    };

    QObject::connect(&net, &NetClient::ready, [&] {
        say("✓ 登录成功: user_id=%s file_port=%d token=%s", qPrintable(net.userId()),
            int(net.filePort()), net.fileToken().isEmpty() ? "无" : "已下发");

        if (net.fileToken().isEmpty() || net.filePort() == 0) {
            fail(QStringLiteral("服务端未下发文件服务参数（Hub 可能未启用文件服务）"));
            return;
        }

        files.configure(net.host(), net.filePort(), net.fileToken(), net.maxFileSize());
        say("→ 上传中 ...");
        files.upload(srcPath);
    });

    QObject::connect(&files, &FileClient::uploadProgress, [](qint64 sent, qint64 total) {
        if (total > 0 && (sent == total || sent % (256 * 1024) < 16 * 1024)) {
            say("  上传 %lld / %lld", (long long)sent, (long long)total);
        }
    });

    QObject::connect(&files, &FileClient::uploadFinished, [&](const QJsonObject &meta) {
        uploadedId = meta.value(QStringLiteral("id")).toString();
        say("✓ 上传完成 id=%s name=%s size=%lld", qPrintable(uploadedId),
            qPrintable(meta.value(QStringLiteral("name")).toString()),
            (long long)meta.value(QStringLiteral("size")).toInteger());

        const QString sha = meta.value(QStringLiteral("sha256")).toString();
        if (sha != QString::fromLatin1(srcSha.toHex())) {
            fail(QStringLiteral("服务端 SHA-256 与本地不一致: %1").arg(sha));
            return;
        }
        say("✓ 服务端 SHA-256 一致");
        say("→ 下载中 ...");
        files.download(uploadedId, dstPath);
    });

    QObject::connect(&files, &FileClient::uploadFailed, [&](const QString &e) {
        fail(QStringLiteral("上传失败: %1").arg(e));
    });

    QObject::connect(&files, &FileClient::downloadFinished, [&](const QString &path) {
        const QByteArray got = sha256Of(path);
        if (got != srcSha) {
            fail(QStringLiteral("下载内容 SHA-256 不一致（期望 %1，实际 %2）")
                     .arg(QString::fromLatin1(srcSha.toHex()), QString::fromLatin1(got.toHex())));
            return;
        }
        say("✓ 下载完成并校验一致: %s", qPrintable(path));
        say("✓ 文件传输端到端通过");
        finish();
    });

    QObject::connect(&files, &FileClient::downloadFailed, [&](const QString &e) {
        fail(QStringLiteral("下载失败: %1").arg(e));
    });

    QObject::connect(&net, &NetClient::authFailed, [&](int code, const QString &message) {
        fail(QStringLiteral("鉴权失败 code=%1 %2").arg(code).arg(message));
    });

    QObject::connect(&net, &NetClient::networkError, [](const QString &message) {
        say("! 网络: %s", qPrintable(message));
    });

    say("连接 %s:%d ...", qPrintable(host), int(port));
    net.connectToHost(host, port, invite, name);

    QTimer::singleShot(timeoutMs, &app, [&] {
        fail(QStringLiteral("超时（%1 ms）").arg(timeoutMs));
    });

    app.exec();
    return exitCode;
}
