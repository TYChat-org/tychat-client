// FileClient 测试：配置、URL 构造、错误路径。
// 不依赖真实服务端，只验证本地逻辑与失败处理。

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>

#include <cstdio>
#include <functional>

#include "core/FileClient.h"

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

static bool waitFor(std::function<bool()> pred, int ms = 2000)
{
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        if (pred()) return true;
        QThread::msleep(5);
    }
    return pred();
}

// ---------------------------------------------------------------------------

static void testNotConfigured()
{
    FileClient fc;
    CHECK(!fc.isConfigured());

    QString err;
    QObject::connect(&fc, &FileClient::uploadFailed, [&](const QString &e) { err = e; });

    fc.upload(QStringLiteral("nonexistent.txt"));
    CHECK(waitFor([&] { return !err.isEmpty(); }));
    CHECK(err.contains(QStringLiteral("未就绪")));
}

static void testConfigured()
{
    FileClient fc;
    fc.configure(QStringLiteral("127.0.0.1"), 8419, QStringLiteral("tok123"), 1024 * 1024);

    CHECK(fc.isConfigured());
    CHECK_EQ(fc.baseUrl(), QStringLiteral("http://127.0.0.1:8419"));
    CHECK_EQ(fc.maxSize(), qint64(1024 * 1024));
}

static void testMissingFile()
{
    FileClient fc;
    fc.configure(QStringLiteral("127.0.0.1"), 8419, QStringLiteral("tok"), 0);

    QString err;
    QObject::connect(&fc, &FileClient::uploadFailed, [&](const QString &e) { err = e; });

    fc.upload(QStringLiteral("D:/definitely/not/here/xyz.bin"));
    CHECK(waitFor([&] { return !err.isEmpty(); }));
    CHECK(err.contains(QStringLiteral("不存在")));
}

static void testTooLarge()
{
    // 建一个 2KB 的临时文件，上限设 1KB
    const QString base = QDir(QCoreApplication::applicationDirPath())
                             .absoluteFilePath(QStringLiteral("../../tmp/fileclient-test"));
    QDir().mkpath(base);
    const QString path = base + QStringLiteral("/big.bin");

    QFile f(path);
    f.open(QIODevice::WriteOnly);
    f.write(QByteArray(2048, 'x'));
    f.close();

    FileClient fc;
    fc.configure(QStringLiteral("127.0.0.1"), 8419, QStringLiteral("tok"), 1024);

    QString err;
    QObject::connect(&fc, &FileClient::uploadFailed, [&](const QString &e) { err = e; });

    fc.upload(path);
    CHECK(waitFor([&] { return !err.isEmpty(); }));
    CHECK(err.contains(QStringLiteral("上限")));

    QFile::remove(path);
}

static void testDownloadNotConfigured()
{
    FileClient fc;
    QString err;
    QObject::connect(&fc, &FileClient::downloadFailed, [&](const QString &e) { err = e; });

    fc.download(QStringLiteral("f_abc"), QStringLiteral("out.bin"));
    CHECK(waitFor([&] { return !err.isEmpty(); }));
    CHECK(err.contains(QStringLiteral("未就绪")));
}

/**
 * 最小 HTTP 文件服务器：只处理 GET /api/files/<id>，支持 Range。
 * 用来验证客户端续传逻辑，不依赖真实 Hub。
 */
class MockFileServer : public QTcpServer
{
public:
    QByteArray payload;
    bool supportsRange = true;

    int lastRangeStart = -1;   // -1 表示这次请求没带 Range
    int requestCount = 0;
    QByteArray lastHead;       // 诊断用：服务器收到的原始请求头

protected:
    void incomingConnection(qintptr fd) override
    {
        auto *sock = new QTcpSocket(this);
        sock->setSocketDescriptor(fd);
        connect(sock, &QTcpSocket::disconnected, sock, &QTcpSocket::deleteLater);
        connect(sock, &QTcpSocket::disconnected, this, [this, sock] {
            m_buffers.remove(sock);
        });

        connect(sock, &QTcpSocket::readyRead, this, [this, sock] {
            // HTTP 请求可能分多个 TCP 包到达，必须累积而不是每次丢弃
            QByteArray &buf = m_buffers[sock];
            buf += sock->readAll();

            const int headEnd = buf.indexOf("\r\n\r\n");
            if (headEnd < 0) return; // 还没收全请求头

            const QByteArray head = buf.left(headEnd);
            m_buffers.remove(sock);
            lastHead = head;

            ++requestCount;

            // 注意：Qt 发送 header 时会规范化成小写（range），这里必须大小写不敏感
            const QByteArray lower = head.toLower();
            int start = 0;
            const int rangePos = lower.indexOf("range: bytes=");
            if (rangePos >= 0 && supportsRange) {
                const int lineEnd = head.indexOf("\r\n", rangePos);
                const QByteArray range = head.mid(rangePos + 13, lineEnd - rangePos - 13);
                start = range.left(range.indexOf('-')).toInt();
                lastRangeStart = start;
            }

            if (start >= payload.size()) {
                const QByteArray resp =
                    "HTTP/1.1 416 Range Not Satisfiable\r\n"
                    "Content-Range: bytes */" + QByteArray::number(payload.size()) + "\r\n"
                    "Content-Length: 0\r\n"
                    "Connection: close\r\n\r\n";
                sock->write(resp);
                sock->disconnectFromHost();
                return;
            }

            const QByteArray body = payload.mid(start);
            QByteArray resp;
            if (start > 0) {
                resp = "HTTP/1.1 206 Partial Content\r\n"
                       "Content-Range: bytes " + QByteArray::number(start) + "-"
                       + QByteArray::number(payload.size() - 1) + "/"
                       + QByteArray::number(payload.size()) + "\r\n";
            } else {
                resp = "HTTP/1.1 200 OK\r\n";
            }
            resp += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
            resp += "Accept-Ranges: bytes\r\n";
            resp += "Connection: close\r\n\r\n";
            resp += body;
            sock->write(resp);
            sock->disconnectFromHost();
        });
    }

private:
    QHash<QTcpSocket *, QByteArray> m_buffers;
};

/** 等下载结束；返回 savePath 或 "FAIL:<原因>" */
static QString waitDownload(FileClient &client, const QString &fileId, const QString &savePath)
{
    QString result;
    QEventLoop loop;

    const auto okConn = QObject::connect(&client, &FileClient::downloadFinished,
                                         [&](const QString &path) {
                                             result = path;
                                             loop.quit();
                                         });
    const auto failConn = QObject::connect(&client, &FileClient::downloadFailed,
                                           [&](const QString &why) {
                                               result = QStringLiteral("FAIL:") + why;
                                               loop.quit();
                                           });

    client.download(fileId, savePath);

    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    loop.exec();

    QObject::disconnect(okConn);
    QObject::disconnect(failConn);
    return result;
}

static QString tmpDownloadPath(const QString &name)
{
    const QString dir = QDir(QCoreApplication::applicationDirPath())
                            .absoluteFilePath(QStringLiteral("../../tmp/dl-"));
    QDir().mkpath(dir);
    return dir + QStringLiteral("/") + name;
}

static void testDownloadResumesFromPart()
{
    MockFileServer server;
    server.payload = QByteArray("0123456789abcdefghij"); // 20 字节
    server.listen(QHostAddress::LocalHost, 0);

    FileClient client;
    client.configure(QStringLiteral("127.0.0.1"), server.serverPort(), QStringLiteral("t"), 0);

    const QString save = tmpDownloadPath(QStringLiteral("resume.bin"));
    const QString part = save + QStringLiteral(".part");
    QFile::remove(save);
    QFile::remove(part);

    // 预置 8 字节残片，模拟上次下到一半断了
    {
        QFile f(part);
        f.open(QIODevice::WriteOnly);
        f.write("01234567");
    }

    const QString result = waitDownload(client, QStringLiteral("f1"), save);


    CHECK_EQ(result, save);
    CHECK_EQ(server.lastRangeStart, 8); // 客户端确实带了 Range: bytes=8-

    QFile f(save);
    CHECK(f.open(QIODevice::ReadOnly));
    CHECK_EQ(QString::fromUtf8(f.readAll()), QStringLiteral("0123456789abcdefghij"));
    f.close();

    CHECK(!QFile::exists(part)); // 完成后残片被改名，不残留

    server.close();
}

static void testDownloadRestartsWhenServerIgnoresRange()
{
    MockFileServer server;
    server.payload = QByteArray("0123456789abcdefghij");
    server.supportsRange = false;
    server.listen(QHostAddress::LocalHost, 0);

    FileClient client;
    client.configure(QStringLiteral("127.0.0.1"), server.serverPort(), QStringLiteral("t"), 0);

    const QString save = tmpDownloadPath(QStringLiteral("norange.bin"));
    const QString part = save + QStringLiteral(".part");
    QFile::remove(save);
    QFile::remove(part);

    {
        QFile f(part);
        f.open(QIODevice::WriteOnly);
        f.write("0123"); // 4 字节残片
    }

    const QString result = waitDownload(client, QStringLiteral("f2"), save);

    CHECK_EQ(result, save);

    QFile f(save);
    CHECK(f.open(QIODevice::ReadOnly));
    // 服务端回 200 全量，客户端必须整体覆盖而不是追加
    CHECK_EQ(QString::fromUtf8(f.readAll()), QStringLiteral("0123456789abcdefghij"));
    f.close();

    server.close();
}

static void testDownloadClearsStalePartOn416()
{
    MockFileServer server;
    server.payload = QByteArray("0123456789"); // 只有 10 字节
    server.listen(QHostAddress::LocalHost, 0);

    FileClient client;
    client.configure(QStringLiteral("127.0.0.1"), server.serverPort(), QStringLiteral("t"), 0);

    const QString save = tmpDownloadPath(QStringLiteral("stale.bin"));
    const QString part = save + QStringLiteral(".part");
    QFile::remove(save);
    QFile::remove(part);

    // 残片比服务器上的文件还大：说明文件被换过
    {
        QFile f(part);
        f.open(QIODevice::WriteOnly);
        f.write(QByteArray(50, 'z'));
    }

    const QString result = waitDownload(client, QStringLiteral("f3"), save);

    CHECK(result.startsWith(QStringLiteral("FAIL:")));
    CHECK(!QFile::exists(part)); // 残片被清理，用户可以重试
    CHECK(!QFile::exists(save));

    server.close();
}

int runFileClientTests()
{
    testNotConfigured();
    testConfigured();
    testMissingFile();
    testTooLarge();
    testDownloadNotConfigured();

    testDownloadResumesFromPart();
    testDownloadRestartsWhenServerIgnoresRange();
    testDownloadClearsStalePartOn416();

    std::printf("[fileclient] 通过 %d 项，失败 %d 项\n", g_pass, g_fail);
    return g_fail;
}
