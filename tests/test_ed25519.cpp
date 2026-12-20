// Ed25519 验签测试（RFC 8032 官方向量 + Node 生成的向量）。

#include <QByteArray>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QSettings>
#include <QTemporaryDir>
#include <cstdio>

#include "core/Ed25519.h"
#include "core/PluginPackage.h"
#include "core/PublisherTrust.h"

using namespace tychat;

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond)                                                        \
    do {                                                                   \
        if (cond) {                                                        \
            ++g_pass;                                                      \
        } else {                                                           \
            ++g_fail;                                                      \
            std::fprintf(stderr, "FAIL  line %d : %s\n", __LINE__, #cond); \
        }                                                                  \
    } while (0)

#define CHECK_EQ(actual, expected)                                          \
    do {                                                                    \
        const auto a_ = (actual);                                           \
        const auto e_ = (expected);                                         \
        if (a_ == e_) {                                                     \
            ++g_pass;                                                       \
        } else {                                                            \
            ++g_fail;                                                       \
            std::fprintf(stderr, "FAIL  line %d : %s != %s\n", __LINE__, #actual, #expected); \
        }                                                                   \
    } while (0)

static QByteArray hex(const char *s)
{
    return QByteArray::fromHex(s);
}

int runEd25519Tests()
{
    // RFC 8032 §7.1 TEST 1：空消息
    const QByteArray pub1 = hex("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a");
    const QByteArray sig1 = hex("e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
                                "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b");
    CHECK(ed25519Verify(pub1, QByteArray(), sig1));
    CHECK(!ed25519Verify(pub1, QByteArray("x"), sig1));
    CHECK(!ed25519Verify(pub1, QByteArray(), QByteArray(64, '\0')));
    QByteArray badSig1 = sig1;
    badSig1[0] = char(badSig1[0] ^ 1);
    CHECK(!ed25519Verify(pub1, QByteArray(), badSig1));

    // RFC 8032 §7.1 TEST 3（2 字节消息 0xaf82）
    const QByteArray pub3 = hex("fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025");
    const QByteArray msg3 = hex("af82");
    const QByteArray sig3 = hex("6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac"
                                "18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a");
    CHECK(ed25519Verify(pub3, msg3, sig3));
    QByteArray badMsg = msg3;
    badMsg[0] = char(badMsg[0] ^ 1);
    CHECK(!ed25519Verify(pub3, badMsg, sig3));

    // 非 32/64 字节输入
    CHECK(!ed25519Verify(pub3.left(31), msg3, sig3));
    CHECK(!ed25519Verify(pub3, msg3, sig3.left(63)));

    // ---- 客户端 PluginPackage 验签（包由 sdk/xprpack.cjs 生成并签名）----
    {
        const QByteArray pkg = QByteArray::fromBase64("WFBSUExVRwABAAAAgAEAAAIAAACMAAAAgAEAAKAAAAAAAAAA2/IhhSgeZLxKvQyeG3ag0kbjl4DOrsJNzf21d8SPm0QBAAAAc2lnZGVtbwAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAOetvuWQjea8lOekugAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAxLjAuMAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAJNpaoCdXm6pR7OP62punIS9tFt1WW40wL8Re9anhz18AgAAALIuDXFYU0lHAQAAALjh10E0+rii4lAH9oryZ+EhsQvUmYF2z1HNph2bTiVT6A0Qnj+tWggyNn463az0tGqzOR4Qth29qP6vmcPVs7Jj8nGjuekzJY/czT8KnVHYslToEmYzj40W5sqeHWmSAAAAAAAAAAAAN/TaS2FGPURB86hvHFZYvb0evloT9LiE0vcy8M1iX8B9+gR0ln1GjB6IBVi4uFqOytOELZ09+QO9MYR4yryP7gKBcT5Vdk72Cpsao61u8sdM5IfRmcRKrjjm9I/BASxiKRwxN9iBm830wC2BVFKTKGd2I/oXUL06G92WAFoZplhYyDi0vG3ZxtODYMs91ZwvXPSS2WIoJY03MZCFYZVaVw==");
        const QString tmpDir = QDir(QCoreApplication::applicationDirPath())
                                   .absoluteFilePath(QStringLiteral("../../tmp/pkg-test/sigtest"));
        QDir(tmpDir).removeRecursively();
        CHECK(QDir().mkpath(tmpDir));
        const QString p = tmpDir + QStringLiteral("/sig.xprplugin");
        {
            QFile f(p);
            CHECK(f.open(QIODevice::WriteOnly));
            CHECK(f.write(pkg) == pkg.size());
        }
        PluginPackageHeader hdr;
        QString err;
        CHECK(PluginPackage::readHeader(p, &hdr, &err));
        CHECK(hdr.signaturePresent);
        CHECK(hdr.signatureValid);
        CHECK(hdr.publisherKeyId.size() == 16);
        CHECK(hdr.publisherPublicKeyHex.size() == 64);
        CHECK_EQ(hdr.pluginId, QStringLiteral("sigdemo"));
        const QString base = tmpDir + QStringLiteral("/ExPlugin");
        QString id;
        CHECK(PluginPackage::install(p, base, false, &id, &err));
        CHECK_EQ(id, QStringLiteral("sigdemo"));
        CHECK(QFile::exists(base + QStringLiteral("/sigdemo/plugin.json")));

        // 坏签名：改 reserved 区签名首字节（offset 312），结构/CRC/payload 都还是好的
        QByteArray bad = pkg;
        bad[312] = char(bad[312] ^ 1);
        const QString pBad = tmpDir + QStringLiteral("/badsig.xprplugin");
        {
            QFile f(pBad);
            CHECK(f.open(QIODevice::WriteOnly));
            f.write(bad);
        }
        PluginPackageHeader hdrBad;
        err.clear();
        CHECK(PluginPackage::readHeader(pBad, &hdrBad, &err));
        CHECK(hdrBad.signaturePresent);
        CHECK(!hdrBad.signatureValid);
        QString id2;
        err.clear();
        CHECK(!PluginPackage::install(pBad, base, true, &id2, &err));
        CHECK(err.contains(QStringLiteral("签名无效")));

        // 未签名（reserved 区清零）：仍允许安装（兼容旧包）
        QByteArray unsignedPkg = pkg;
        for (int i = 272; i < 384; ++i) unsignedPkg[i] = 0;
        const QString pUn = tmpDir + QStringLiteral("/unsigned.xprplugin");
        {
            QFile f(pUn);
            CHECK(f.open(QIODevice::WriteOnly));
            f.write(unsignedPkg);
        }
        PluginPackageHeader hdrUn;
        CHECK(PluginPackage::readHeader(pUn, &hdrUn, &err));
        CHECK(!hdrUn.signaturePresent);
        err.clear();
        CHECK(PluginPackage::install(pUn, base, true, &id2, &err));
        CHECK_EQ(id2, QStringLiteral("sigdemo"));

        // 篡改 payload：payload SHA-256 拒绝
        QByteArray tam = pkg;
        tam[tam.size() - 1] = char(tam[tam.size() - 1] ^ 1);
        const QString pTam = tmpDir + QStringLiteral("/tampered.xprplugin");
        {
            QFile f(pTam);
            CHECK(f.open(QIODevice::WriteOnly));
            f.write(tam);
        }
        err.clear();
        CHECK(!PluginPackage::install(pTam, base, true, &id2, &err));
    }

    // ---- 发布者信任存储 ----
    {
        const QString tmpDir = QDir(QCoreApplication::applicationDirPath())
                                   .absoluteFilePath(QStringLiteral("../../tmp/pkg-test/sigtest"));
        QDir(tmpDir).removeRecursively();
        CHECK(QDir().mkpath(tmpDir));
        const QString oldOrg = QCoreApplication::organizationName();
        const QString oldApp = QCoreApplication::applicationName();
        const QSettings::Format oldFmt = QSettings::defaultFormat();
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, tmpDir);
        QCoreApplication::setOrganizationName(QStringLiteral("TYChatTest"));
        QCoreApplication::setApplicationName(QStringLiteral("PublisherTrustTest"));
        const QString kid = QStringLiteral("0123456789abcdef");
        PublisherTrust::untrust(kid);
        CHECK(!PublisherTrust::isTrusted(kid));
        CHECK(PublisherTrust::trust(kid, QStringLiteral("aabbcc")));
        CHECK(PublisherTrust::isTrusted(kid));
        CHECK(PublisherTrust::list().size() == 1);
        PublisherTrust::untrust(kid);
        CHECK(!PublisherTrust::isTrusted(kid));
        QSettings::setDefaultFormat(oldFmt);
        QCoreApplication::setOrganizationName(oldOrg);
        QCoreApplication::setApplicationName(oldApp);
    }

    std::printf("[ed25519] 通过 %d 项，失败 %d 项（含 PluginPackage 验签 / 发布者信任）\n", g_pass, g_fail);
    return g_fail;
}
