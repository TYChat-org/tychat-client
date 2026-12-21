// 客户端插件源测试：本地目录源（fetchIndex/checkUpdates/updateFromSource/rollbackPlugin）+ 发布者校验。

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <cstdio>

#include "core/PluginPackage.h"
#include "core/PluginSource.h"
#include "core/PublisherTrust.h"

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond)                                                                \
    do {                                                                           \
        if (cond) { ++g_pass; }                                                    \
        else {                                                                     \
            ++g_fail;                                                              \
            std::fprintf(stderr, "FAIL  source line %d : %s\n", __LINE__, #cond);   \
        }                                                                          \
    } while (0)

#define CHECK_EQ(actual, expected)                                                 \
    do {                                                                           \
        const auto a_ = (actual);                                                  \
        const auto e_ = (expected);                                                \
        if (a_ == e_) { ++g_pass; }                                                \
        else {                                                                     \
            ++g_fail;                                                              \
            std::fprintf(stderr, "FAIL  source line %d : %s != %s\n", __LINE__, #actual, #expected); \
        }                                                                          \
    } while (0)

static bool writeBytes(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return false;
    return f.write(data) == data.size();
}

static bool writeSource(const QString &dir, const QString &file, const QString &id, const QString &ver)
{
    QDir().mkpath(dir);
    QJsonObject plug;
    plug.insert(QStringLiteral("id"), id);
    plug.insert(QStringLiteral("version"), ver);
    plug.insert(QStringLiteral("file"), file);
    QJsonObject root;
    root.insert(QStringLiteral("plugins"), QJsonArray{plug});
    return writeBytes(dir + QStringLiteral("/index.json"), QJsonDocument(root).toJson());
}

int runPluginSourceTests()
{
    const QByteArray p100 = QByteArray::fromBase64("WFBSUExVRwABAAAAgAEAAAIAAACVAAAAgAEAAKAAAAAAAAAAqB+DCn1guGqLg4Qjhq5ymLm8LskHICcecTPVv5tvt8IBAAAAc3JjZGVtbwAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAOa6kOa1i+ivleaPkuS7tgAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAxLjAuMAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAWlicJYdW5iY8HqRtz7ai/Xj2ou72cNBJOdbDUMn/bWAgAAABMN9rRYU0lHAQAAAHoXSnwuaqvIRGyRYmOUXtgYY/2ODw6h6vKRskpG05H2Tllfdptqn7dh3OXoI/Af6PViO9J6GaX1Ylm+KAbj8OwSAD41qinnbBms/GKaP4efrEUjuI+ihsQSVICy1YiRBgAAAAAAAAAAVLrmLLnH9jfJmdOSG4WA7VqHRd4RnGEfQw4pSmbty2SaH99Fi9nMEbXYX7/R4zScey3OOrdFnK+NvYaIO5hx1xLVJKOopOsCpMwK53rXP5hCetpZABgPBAWC0dzpefR/eDQDreqUZD2Gz4ujpwLkPC71BXtWZCEskD8G6TGjIqqU+TzlIIk3oqLL8V9okEvggS2dPPn4cAJiWsuxDewWDw==");
    const QByteArray p110 = QByteArray::fromBase64("WFBSUExVRwABAAAAgAEAAAIAAACVAAAAgAEAAKAAAAAAAAAAC3rK1ii/dNrx6R4sHnfw1M04knIOASzMbnHMHohcUdsBAAAAc3JjZGVtbwAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAOa6kOa1i+ivleaPkuS7tgAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAxLjEuMAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAO6rH8MPujeDxY8ckmMxYBjxQw6WEAH9fEkWoT2NTzQuAgAAAM+9hPRYU0lHAQAAAHoXSnwuaqvIRGyRYmOUXtgYY/2ODw6h6vKRskpG05H2eeU03Bo7WJL95S92cm2OfIeKHdE1971fkitxDwdQLUDP1ASWa4uKeqP/3NAV94onbGXNqJlqDl9zRwGnUbUCDgAAAAAAAAAA33kefhYLLFHNtVNMELhhvrn0Yh2LWvPXxdaQchCVoshLoW/9YW+pzkYoag5lGKe/aC32nl4a3Qs39PiVEjrEMi4ikOyhIZ3nrg7Zj6BCj9ghYqhy8dxXawL0cI2Cs0xFDvOWIc2ZTmODa49/25+anrra8SkzBVF0p0Hvbj/CWoI9/j+TQUP6WikjWirRZIR/cViT6jMNDj8w0j3e+lrCZA==");
    const QByteArray p120 = QByteArray::fromBase64("WFBSUExVRwABAAAAgAEAAAIAAACVAAAAgAEAAKAAAAAAAAAAb02cIy4mcYH0zIfgCBN4Yy7AXvC3Buo85fseq4HvtlABAAAAc3JjZGVtbwAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAOa6kOa1i+ivleaPkuS7tgAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAxLjIuMAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAHFbTJtFOWVAslGwztuY9o24KgThBQdifciqCyllAvYHAgAAAOCVr0RYU0lHAQAAAAQ9WTMOsGbt0ESeP73oDQul4hPTXqPB+TV7hQBNPNCfYvR64hyLNeyVBlIMYKIXUhQOCd+6XdTZStVYOgD4n/TRpINcuDxEPJ2PYEGCuCdMz912PIf53h7wKgmHDUy4BQAAAAAAAAAAjBjRrSAi2Y72CeqjFDBWDiIyzIOABIp9Vq4VLckYZna0+31oLQzJgk05LsGUervfSgH3S3R9bNczQiN2ugLXAX/F/YWaKe5AYLI6E3BbQ+PUp0yLjORd2hQYACiuCceNTRuZSk64NIhEPGKgYuuGmMxsn+XxxZR1qyUpiNKGLImDUtZ07x34UavoeXmpM5Ua8cSw18R2YUuZcM8bVZimpQ==");
    const QByteArray p111u = QByteArray::fromBase64("WFBSUExVRwABAAAAgAEAAAIAAACVAAAAgAEAAKAAAAAAAAAAdvFHPf4toBRACIiWG6w9sgNRuxxbMFHoUfI2CIIoWL0BAAAAc3JjZGVtbwAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAOa6kOa1i+ivleaPkuS7tgAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAxLjEuMQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAMR2srsFGayAm9oCQT7k6q/eZsGXGNNoBrPMEYp+vOZvAgAAAHTJBAUAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAyhlrYIqwGwKHbplGfxakwTJGs8tz8SWGxd12bNqYgK9bgCv1DFo9X5HBya3TQZivUXz0d3AClZ4Zaz2p3a+X5fz4EZ2BzMpdqtBGSnR/bFytrAtUhyeirgg+GKr2/xqiMDYXKGNdmnKNxdAaA/vGT0elibPYlZ3HYc3zYIscGAXyOT8MHrhZae99j89FK/1/IclQurC4V8//TRuSfUYBAQ==");

    const QString root = QDir(QCoreApplication::applicationDirPath())
                             .absoluteFilePath(QStringLiteral("../../tmp/pkg-test/source-test"));
    QDir(root).removeRecursively();
    QDir().mkpath(root);

    const QString base = tychat::PluginSource::baseDir();
    QDir(base).removeRecursively();

    const QString oldOrg = QCoreApplication::organizationName();
    const QString oldApp = QCoreApplication::applicationName();
    const QSettings::Format oldFmt = QSettings::defaultFormat();
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, root + QStringLiteral("/settings"));
    QCoreApplication::setOrganizationName(QStringLiteral("TYChatTest"));
    QCoreApplication::setApplicationName(QStringLiteral("PluginSourceTest"));

    const QString src1 = root + QStringLiteral("/src1");
    CHECK(writeBytes(src1 + QStringLiteral("/srcdemo-1.1.0.xprplugin"), p110));
    CHECK(writeSource(src1, QStringLiteral("srcdemo-1.1.0.xprplugin"), QStringLiteral("srcdemo"), QStringLiteral("1.1.0")));
    const QString srcU = root + QStringLiteral("/srcU");
    CHECK(writeBytes(srcU + QStringLiteral("/srcdemo-1.1.1.xprplugin"), p111u));
    CHECK(writeSource(srcU, QStringLiteral("srcdemo-1.1.1.xprplugin"), QStringLiteral("srcdemo"), QStringLiteral("1.1.1")));
    const QString src2 = root + QStringLiteral("/src2");
    CHECK(writeBytes(src2 + QStringLiteral("/srcdemo-1.2.0.xprplugin"), p120));
    CHECK(writeSource(src2, QStringLiteral("srcdemo-1.2.0.xprplugin"), QStringLiteral("srcdemo"), QStringLiteral("1.2.0")));

    const QString p100Path = root + QStringLiteral("/p100.xprplugin");
    CHECK(writeBytes(p100Path, p100));
    tychat::PluginPackageHeader hdr100;
    QString err;
    CHECK(tychat::PluginPackage::readHeader(p100Path, &hdr100, &err));
    CHECK(hdr100.signatureValid);
    QString id;
    CHECK(tychat::PluginPackage::install(p100Path, base, false, &id, &err));
    CHECK_EQ(id, QStringLiteral("srcdemo"));
    tychat::PublisherTrust::trust(hdr100.publisherKeyId, hdr100.publisherPublicKeyHex);
    tychat::PublisherTrust::rememberPluginPublisher(QStringLiteral("srcdemo"), hdr100.publisherKeyId);
    CHECK_EQ(tychat::PluginSource::installedVersion(QStringLiteral("srcdemo")), QStringLiteral("1.0.0"));

    tychat::PluginSource::setSourceUrl(src1);
    CHECK_EQ(tychat::PluginSource::sourceUrl(), src1);

    QList<tychat::PluginSource::IndexEntry> idx;
    CHECK(tychat::PluginSource::fetchIndex(src1, &idx, &err));
    CHECK_EQ(idx.size(), 1);
    CHECK_EQ(idx[0].id, QStringLiteral("srcdemo"));
    CHECK_EQ(idx[0].version, QStringLiteral("1.1.0"));
    QList<tychat::PluginSource::UpdateInfo> ups;
    CHECK(tychat::PluginSource::checkUpdates(src1, &ups, &err));
    CHECK_EQ(ups.size(), 1);
    CHECK(ups[0].hasUpdate);
    CHECK_EQ(ups[0].localVersion, QStringLiteral("1.0.0"));
    CHECK_EQ(ups[0].remoteVersion, QStringLiteral("1.1.0"));

    err.clear();
    CHECK(!tychat::PluginSource::updateFromSource(QStringLiteral("srcdemo"), srcU, nullptr, &err));
    CHECK(err.contains(QStringLiteral("签名")));
    CHECK_EQ(tychat::PluginSource::installedVersion(QStringLiteral("srcdemo")), QStringLiteral("1.0.0"));

    err.clear();
    CHECK(!tychat::PluginSource::updateFromSource(QStringLiteral("srcdemo"), src2, nullptr, &err));
    CHECK(err.contains(QStringLiteral("受信任")));
    CHECK_EQ(tychat::PluginSource::installedVersion(QStringLiteral("srcdemo")), QStringLiteral("1.0.0"));

    const QString p120Path = root + QStringLiteral("/p120.xprplugin");
    CHECK(writeBytes(p120Path, p120));
    tychat::PluginPackageHeader hdr120;
    CHECK(tychat::PluginPackage::readHeader(p120Path, &hdr120, &err));
    CHECK(hdr120.signatureValid);
    tychat::PublisherTrust::trust(hdr120.publisherKeyId, hdr120.publisherPublicKeyHex);
    err.clear();
    CHECK(!tychat::PluginSource::updateFromSource(QStringLiteral("srcdemo"), src2, nullptr, &err));
    CHECK(err.contains(QStringLiteral("发布者不一致")));
    CHECK_EQ(tychat::PluginSource::installedVersion(QStringLiteral("srcdemo")), QStringLiteral("1.0.0"));

    QString ver;
    err.clear();
    CHECK(tychat::PluginSource::updateFromSource(QStringLiteral("srcdemo"), src1, &ver, &err));
    CHECK_EQ(ver, QStringLiteral("1.1.0"));
    CHECK_EQ(tychat::PluginSource::installedVersion(QStringLiteral("srcdemo")), QStringLiteral("1.1.0"));

    QString restored;
    err.clear();
    CHECK(tychat::PluginSource::rollbackPlugin(QStringLiteral("srcdemo"), &restored, &err));
    CHECK_EQ(restored, QStringLiteral("1.0.0"));
    CHECK_EQ(tychat::PluginSource::installedVersion(QStringLiteral("srcdemo")), QStringLiteral("1.0.0"));

    err.clear();
    CHECK(tychat::PluginSource::rollbackPlugin(QStringLiteral("srcdemo"), &restored, &err));
    CHECK_EQ(restored, QStringLiteral("1.1.0"));

    err.clear();
    CHECK(!tychat::PluginSource::rollbackPlugin(QStringLiteral("nosuch"), &restored, &err));

    // ---- HTTP 插件源（本地 QTcpServer 模拟）：fetchIndex / checkUpdates / updateFromSource / 404 ----
    {
        QTcpServer server;
        CHECK(server.listen(QHostAddress::LocalHost, 0));
        if (server.isListening()) {
            const QByteArray indexJson = QByteArrayLiteral(
                "{\"plugins\":[{\"id\":\"srcdemo\",\"version\":\"1.1.0\",\"file\":\"srcdemo-1.1.0.xprplugin\"}]}");
            QObject::connect(&server, &QTcpServer::newConnection, &server, [&server, &indexJson, &p110]() {
                while (QTcpSocket *s = server.nextPendingConnection()) {
                    QObject::connect(s, &QTcpSocket::readyRead, s, [s, &indexJson, &p110]() {
                        QByteArray buf = s->property("buf").toByteArray();
                        buf += s->readAll();
                        s->setProperty("buf", buf);
                        if (!buf.contains("\r\n\r\n")) return;
                        const int sp1 = buf.indexOf(' ');
                        const int sp2 = buf.indexOf(' ', sp1 + 1);
                        QString path = (sp1 >= 0 && sp2 > sp1) ? QString::fromLatin1(buf.mid(sp1 + 1, sp2 - sp1 - 1)) : QString();
                        QByteArray body;
                        QByteArray status = "200 OK";
                        QByteArray ctype = "application/json";
                        if (path == QLatin1String("/index.json")) {
                            body = indexJson;
                        } else if (path == QLatin1String("/srcdemo-1.1.0.xprplugin")) {
                            body = p110;
                            ctype = "application/octet-stream";
                        } else {
                            status = "404 Not Found";
                            body = "{\"error\":\"not found\"}";
                        }
                        QByteArray resp = "HTTP/1.1 " + status + "\r\nContent-Type: " + ctype + "\r\nContent-Length: " +
                                          QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
                        s->write(resp);
                        s->flush();
                        s->disconnectFromHost();
                    });
                    QObject::connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
                }
            });
            const QString httpSrc = QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());

            QList<tychat::PluginSource::IndexEntry> hidx;
            err.clear();
            CHECK(tychat::PluginSource::fetchIndex(httpSrc, &hidx, &err));
            CHECK_EQ(hidx.size(), 1);
            if (!hidx.isEmpty()) {
                CHECK_EQ(hidx[0].id, QStringLiteral("srcdemo"));
                CHECK_EQ(hidx[0].version, QStringLiteral("1.1.0"));
                CHECK_EQ(hidx[0].file, QStringLiteral("srcdemo-1.1.0.xprplugin"));
            }

            // 覆盖安装回 1.0.0，再从 HTTP 源检查到 1.1.0 更新
            QString id0;
            err.clear();
            CHECK(tychat::PluginPackage::install(p100Path, base, true, &id0, &err));
            CHECK_EQ(tychat::PluginSource::installedVersion(QStringLiteral("srcdemo")), QStringLiteral("1.0.0"));
            QList<tychat::PluginSource::UpdateInfo> https;
            err.clear();
            CHECK(tychat::PluginSource::checkUpdates(httpSrc, &https, &err));
            CHECK_EQ(https.size(), 1);
            if (!https.isEmpty()) {
                CHECK(https[0].hasUpdate);
                CHECK_EQ(https[0].localVersion, QStringLiteral("1.0.0"));
                CHECK_EQ(https[0].remoteVersion, QStringLiteral("1.1.0"));
            }
            QString hver;
            err.clear();
            CHECK(tychat::PluginSource::updateFromSource(QStringLiteral("srcdemo"), httpSrc, &hver, &err));
            CHECK_EQ(hver, QStringLiteral("1.1.0"));
            CHECK_EQ(tychat::PluginSource::installedVersion(QStringLiteral("srcdemo")), QStringLiteral("1.1.0"));

            // 404：index / 包路径不存在都报错不崩溃
            QList<tychat::PluginSource::IndexEntry> bad;
            err.clear();
            CHECK(!tychat::PluginSource::fetchIndex(httpSrc + QStringLiteral("/nope"), &bad, &err));
            CHECK(!err.isEmpty());
            server.close();
        }
    }

    QDir(base).removeRecursively();
    QSettings::setDefaultFormat(oldFmt);
    QCoreApplication::setOrganizationName(oldOrg);
    QCoreApplication::setApplicationName(oldApp);

    std::printf("[pluginsource] 通过 %d 项，失败 %d 项（本地源/检查更新/更新/回滚/发布者校验）\n", g_pass, g_fail);
    return g_fail;
}
