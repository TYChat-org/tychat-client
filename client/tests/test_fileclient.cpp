// FileClient 测试：配置、URL 构造、错误路径。
// 不依赖真实服务端，只验证本地逻辑与失败处理。

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QThread>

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

int runFileClientTests()
{
    testNotConfigured();
    testConfigured();
    testMissingFile();
    testTooLarge();
    testDownloadNotConfigured();

    std::printf("[fileclient] 通过 %d 项，失败 %d 项\n", g_pass, g_fail);
    return g_fail;
}
