// PluginPackage 测试：.xprplugin 读取、校验、安装、安全路径。

#include <QByteArray>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>

#include <cstdio>
#include <cstring>

#include "core/PluginPackage.h"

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

// ---------------------------------------------------------------------------
// 造包工具（与 sdk/node/xprpack.cjs 同一格式）
// ---------------------------------------------------------------------------

static quint32 crc32(const QByteArray &b, int len)
{
    static quint32 table[256];
    static bool ready = false;
    if (!ready) {
        for (quint32 i = 0; i < 256; ++i) {
            quint32 c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xedb88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        ready = true;
    }
    quint32 c = 0xffffffffu;
    for (int i = 0; i < len; ++i) c = table[(c ^ quint8(b.at(i))) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}

static QByteArray sha256(const QByteArray &d)
{
    return QCryptographicHash::hash(d, QCryptographicHash::Sha256);
}

static void put32(QByteArray &b, int off, quint32 v)
{
    b[off] = char(v & 0xff);
    b[off + 1] = char((v >> 8) & 0xff);
    b[off + 2] = char((v >> 16) & 0xff);
    b[off + 3] = char((v >> 24) & 0xff);
}

static void putText(QByteArray &b, int off, int size, const QByteArray &s)
{
    const QByteArray cut = s.left(size);
    std::memcpy(b.data() + off, cut.constData(), size_t(cut.size()));
}

static QByteArray makeArchive(const QList<QPair<QString, QByteArray>> &files)
{
    QByteArray out("XARCH1\0\0", 8);
    QByteArray countBuf(4, '\0');
    put32(countBuf, 0, quint32(files.size()));
    out += countBuf;

    for (const auto &f : files) {
        const QByteArray path = f.first.toUtf8();
        QByteArray lenBuf(2, '\0');
        lenBuf[0] = char(path.size() & 0xff);
        lenBuf[1] = char((path.size() >> 8) & 0xff);
        out += lenBuf;
        out += path;

        QByteArray sizeBuf(4, '\0');
        put32(sizeBuf, 0, quint32(f.second.size()));
        out += sizeBuf;
        out += f.second;
    }
    return out;
}

static QByteArray makePackageFromArchive(const QString &id, const QString &name,
                                         const QString &version, const QByteArray &manifest,
                                         const QByteArray &archive, quint32 fileCount,
                                         quint32 flags = 0)
{
    // 与 xprpack 一致：zlib 流（去掉 qCompress 的 4 字节长度前缀）
    const QByteArray qtZ = qCompress(archive, 9);
    const QByteArray payload = qtZ.mid(4);

    QByteArray h(384, '\0');
    std::memcpy(h.data(), "XPRPLUG\0", 8);
    put32(h, 8, 1);                 // formatVersion
    put32(h, 12, 384);              // headerSize
    put32(h, 16, flags);            // flags
    put32(h, 20, quint32(archive.size())); // archiveSize
    put32(h, 24, 384);              // payloadOffset
    put32(h, 28, quint32(payload.size()));
    put32(h, 32, 0);                // payloadSize hi32
    std::memcpy(h.data() + 36, sha256(payload).constData(), 32);
    put32(h, 68, 1);                // archiveVersion
    putText(h, 72, 64, id.toUtf8());
    putText(h, 136, 64, name.toUtf8());
    putText(h, 200, 32, version.toUtf8());
    std::memcpy(h.data() + 232, sha256(manifest).constData(), 32);
    put32(h, 264, fileCount);
    put32(h, 268, crc32(h, 268));

    return h + payload;
}

static QByteArray makePackage(const QString &id, const QString &name, const QString &version,
                              const QList<QPair<QString, QByteArray>> &files,
                              QByteArray *outManifest = nullptr)
{
    QByteArray manifest;
    for (const auto &f : files) {
        if (f.first == QLatin1String("plugin.json")) {
            manifest = f.second;
            break;
        }
    }
    if (outManifest) *outManifest = manifest;
    return makePackageFromArchive(id, name, version, manifest, makeArchive(files),
                                  quint32(files.size()));
}

/** 改头部字段并重算头部 CRC（仅用于构造超限/非法头部样本） */
static QByteArray patchHeader(QByteArray pkg, int off, quint64 value, bool wide)
{
    put32(pkg, off, quint32(value & 0xffffffffu));
    if (wide) put32(pkg, off + 4, quint32(value >> 32));
    put32(pkg, 268, crc32(pkg, 268));
    return pkg;
}

static QString manifestJson(const QString &id, const QString &name, const QString &version)
{
    QJsonObject o;
    o.insert(QStringLiteral("id"), id);
    o.insert(QStringLiteral("name"), name);
    o.insert(QStringLiteral("version"), version);
    o.insert(QStringLiteral("type"), QStringLiteral("tool"));
    o.insert(QStringLiteral("entry"), QString());
    return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

static QString tmpBase(const QString &name)
{
    const QString base = QDir(QCoreApplication::applicationDirPath())
                             .absoluteFilePath(QStringLiteral("../../tmp/pkg-test"));
    const QString dir = base + QLatin1Char('/') + name;
    QDir(dir).removeRecursively();
    QDir().mkpath(dir);
    return dir;
}

static bool writeFile(const QString &path, const QByteArray &data)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return false;
    return f.write(data) == data.size();
}

// ---------------------------------------------------------------------------

static void testValidInstall()
{
    const QString dir = tmpBase(QStringLiteral("valid"));
    const QString pkg = dir + QStringLiteral("/demo.xprplugin");
    const QString base = dir + QStringLiteral("/ExPlugin");

    const QString m = manifestJson(QStringLiteral("demo"), QStringLiteral("演示"), QStringLiteral("1.0.0"));
    const QByteArray badge("hello badge");
    const QByteArray nested("nested content");
    const QList<QPair<QString, QByteArray>> files = {
        {QStringLiteral("plugin.json"), m.toUtf8()},
        {QStringLiteral("README.txt"), QByteArray("readme")},
        {QStringLiteral("sub/dir/a.txt"), badge},
        {QStringLiteral("sub/b.bin"), nested},
    };
    writeFile(pkg, makePackage(QStringLiteral("demo"), QStringLiteral("演示"), QStringLiteral("1.0.0"), files));

    QString id, err;
    CHECK(PluginPackage::install(pkg, base, false, &id, &err));
    CHECK_EQ(id, QStringLiteral("demo"));

    CHECK(QFile::exists(base + QStringLiteral("/demo/plugin.json")));
    CHECK(QFile::exists(base + QStringLiteral("/demo/README.txt")));
    CHECK(QFile::exists(base + QStringLiteral("/demo/sub/dir/a.txt")));

    QFile f(base + QStringLiteral("/demo/sub/dir/a.txt"));
    CHECK(f.open(QIODevice::ReadOnly));
    CHECK_EQ(f.readAll(), badge);
    f.close();

    // staging 不应残留
    CHECK(QDir(base).entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot,
                               QDir::Name).filter(QStringLiteral(".staging-"))
              .isEmpty());
}

static void testBadMagic()
{
    const QString dir = tmpBase(QStringLiteral("magic"));
    const QString pkg = dir + QStringLiteral("/bad.xprplugin");
    writeFile(pkg, QByteArray(400, 'x'));

    QString err;
    CHECK(!PluginPackage::readHeader(pkg, nullptr, &err));
    CHECK(err.contains(QStringLiteral("magic")));
}

static void testHeaderCrcCorrupt()
{
    const QString dir = tmpBase(QStringLiteral("crc"));
    const QString pkg = dir + QStringLiteral("/demo.xprplugin");
    QByteArray data = makePackage(QStringLiteral("demo"), QStringLiteral("演示"),
                                  QStringLiteral("1.0.0"),
                                  {{QStringLiteral("plugin.json"),
                                    manifestJson(QStringLiteral("demo"), QStringLiteral("演示"),
                                                 QStringLiteral("1.0.0")).toUtf8()}});
    data[100] = char(data.at(100) ^ 0x55); // 改头部（name 区）
    writeFile(pkg, data);

    QString err;
    CHECK(!PluginPackage::readHeader(pkg, nullptr, &err));
    CHECK(err.contains(QStringLiteral("CRC")));
}

static void testPayloadTamper()
{
    const QString dir = tmpBase(QStringLiteral("tamper"));
    const QString pkg = dir + QStringLiteral("/demo.xprplugin");
    QByteArray data = makePackage(QStringLiteral("demo"), QStringLiteral("演示"),
                                  QStringLiteral("1.0.0"),
                                  {{QStringLiteral("plugin.json"),
                                    manifestJson(QStringLiteral("demo"), QStringLiteral("演示"),
                                                 QStringLiteral("1.0.0")).toUtf8()}});
    data[400] = char(data.at(400) ^ 0x01); // payload 区
    writeFile(pkg, data);

    // 头仍然合法（CRC 只覆盖 0..267），但 payload 哈希不匹配
    QString id, err;
    CHECK(!PluginPackage::install(pkg, dir + QStringLiteral("/ExPlugin"), false, &id, &err));
    CHECK(err.contains(QStringLiteral("SHA-256")));
}

static void testPathTraversal()
{
    const QString dir = tmpBase(QStringLiteral("traversal"));
    const QString pkg = dir + QStringLiteral("/evil.xprplugin");

    const QString m = manifestJson(QStringLiteral("evil"), QStringLiteral("坏"), QStringLiteral("1.0.0"));
    const QList<QPair<QString, QByteArray>> files = {
        {QStringLiteral("plugin.json"), m.toUtf8()},
        {QStringLiteral("../escape.txt"), QByteArray("x")},
    };
    writeFile(pkg, makePackage(QStringLiteral("evil"), QStringLiteral("坏"), QStringLiteral("1.0.0"), files));

    QString id, err;
    CHECK(!PluginPackage::install(pkg, dir + QStringLiteral("/ExPlugin"), false, &id, &err));
    CHECK(err.contains(QStringLiteral("不安全路径")));
    CHECK(!QFile::exists(dir + QStringLiteral("/escape.txt")));
}

static void testMissingManifest()
{
    const QString dir = tmpBase(QStringLiteral("nomanifest"));
    const QString pkg = dir + QStringLiteral("/bad.xprplugin");
    writeFile(pkg, makePackage(QStringLiteral("bad"), QStringLiteral("坏"), QStringLiteral("1.0.0"),
                               {{QStringLiteral("a.txt"), QByteArray("a")}}));

    QString id, err;
    CHECK(!PluginPackage::install(pkg, dir + QStringLiteral("/ExPlugin"), false, &id, &err));
    CHECK(err.contains(QStringLiteral("plugin.json")));
}

static void testOverwritePolicy()
{
    const QString dir = tmpBase(QStringLiteral("overwrite"));
    const QString pkg = dir + QStringLiteral("/demo.xprplugin");
    const QString base = dir + QStringLiteral("/ExPlugin");

    const QString m = manifestJson(QStringLiteral("demo"), QStringLiteral("演示"), QStringLiteral("2.0.0"));
    writeFile(pkg, makePackage(QStringLiteral("demo"), QStringLiteral("演示"), QStringLiteral("2.0.0"),
                               {{QStringLiteral("plugin.json"), m.toUtf8()},
                                {QStringLiteral("new.txt"), QByteArray("new")}}));

    QString id, err;
    CHECK(PluginPackage::install(pkg, base, false, &id, &err));

    // 不带 overwrite：失败且保留旧文件
    CHECK(!PluginPackage::install(pkg, base, false, &id, &err));
    CHECK(err.contains(QStringLiteral("已存在")));

    // 带 overwrite：成功
    CHECK(PluginPackage::install(pkg, base, true, &id, &err));
    CHECK(QFile::exists(base + QStringLiteral("/demo/new.txt")));
    CHECK(QDir(base).entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot, QDir::Name)
              .filter(QStringLiteral(".old-"))
              .isEmpty());
}

static void testSafePathRules()
{
    CHECK(PluginPackage::isSafeRelativePath(QStringLiteral("a.txt")));
    CHECK(PluginPackage::isSafeRelativePath(QStringLiteral("sub/dir/a.txt")));
    CHECK(!PluginPackage::isSafeRelativePath(QStringLiteral("")));
    CHECK(!PluginPackage::isSafeRelativePath(QStringLiteral("/abs.txt")));
    CHECK(!PluginPackage::isSafeRelativePath(QStringLiteral("../up.txt")));
    CHECK(!PluginPackage::isSafeRelativePath(QStringLiteral("a/../b.txt")));
    CHECK(!PluginPackage::isSafeRelativePath(QStringLiteral("a/./b.txt")));
    CHECK(!PluginPackage::isSafeRelativePath(QStringLiteral("C:/windows/x.txt")));
    CHECK(!PluginPackage::isSafeRelativePath(QStringLiteral("a\\b.txt")));
    CHECK(!PluginPackage::isSafeRelativePath(QStringLiteral("a//b.txt")));
}

static void testRealHubPackage()
{
    // 该包由 sdk 仓的 xprpack 生成（dist/TYChat-Hub-Plugin.xprplugin）；
    // 不存在时跳过，不影响日常测试。TYCHAT_DIST_DIR 可指向伞仓打包产物目录。
    const QString root = QDir(QCoreApplication::applicationDirPath())
                             .absoluteFilePath(QStringLiteral("../../.."));
    QString distRoot = qEnvironmentVariable("TYCHAT_DIST_DIR");
    if (distRoot.isEmpty()) distRoot = root + QStringLiteral("/dist");
    const QString pkg = distRoot + QStringLiteral("/TYChat-Hub-Plugin.xprplugin");
    if (!QFile::exists(pkg)) {
        std::printf("[pluginpackage] 跳过真实 Hub 包（未找到 dist/TYChat-Hub-Plugin.xprplugin）\n");
        return;
    }

    QString id, err;
    const QString dir = tmpBase(QStringLiteral("realhub"));
    CHECK(PluginPackage::install(pkg, dir + QStringLiteral("/ExPlugin"), false, &id, &err));
    CHECK_EQ(id, QStringLiteral("hub"));
    CHECK(QFile::exists(dir + QStringLiteral("/ExPlugin/hub/plugin.json")));
    CHECK(QFile::exists(dir + QStringLiteral("/ExPlugin/hub/server/hub.js")));
    CHECK(QFile::exists(dir + QStringLiteral("/ExPlugin/hub/node/node.exe")));
    CHECK(QFile::exists(dir + QStringLiteral("/ExPlugin/hub/TYChat-backend.exe")));
}

static void testInputLimits()
{
    const QString dir = tmpBase(QStringLiteral("limits"));
    const QString m = manifestJson(QStringLiteral("demo"), QStringLiteral("演示"), QStringLiteral("1.0.0"));
    const QByteArray good = makePackage(QStringLiteral("demo"), QStringLiteral("演示"),
                                        QStringLiteral("1.0.0"),
                                        {{QStringLiteral("plugin.json"), m.toUtf8()}});

    // payloadSize 超限（256 MiB + 1）
    {
        const QString path = dir + QStringLiteral("/payload-over.xprplugin");
        writeFile(path, patchHeader(good, 28, 256ull * 1024 * 1024 + 1, true));
        PluginPackageHeader hdr;
        QString err;
        CHECK(!PluginPackage::readHeader(path, &hdr, &err));
        CHECK(err.contains(QStringLiteral("payloadSize")));
    }
    // archiveSize 超限
    {
        const QString path = dir + QStringLiteral("/archive-over.xprplugin");
        writeFile(path, patchHeader(good, 20, 256ull * 1024 * 1024 + 1, false));
        PluginPackageHeader hdr;
        QString err;
        CHECK(!PluginPackage::readHeader(path, &hdr, &err));
        CHECK(err.contains(QStringLiteral("archiveSize")));
    }
    // fileCount 超限
    {
        const QString path = dir + QStringLiteral("/count-over.xprplugin");
        writeFile(path, patchHeader(good, 264, 20001, false));
        PluginPackageHeader hdr;
        QString err;
        CHECK(!PluginPackage::readHeader(path, &hdr, &err));
        CHECK(err.contains(QStringLiteral("fileCount")));
    }
    // 归档内单文件 dataSize 超限（声明 128 MiB+1，实际不提供数据）
    {
        QByteArray archive("XARCH1\0\0", 8);
        QByteArray cnt(4, '\0');
        put32(cnt, 0, 2);
        archive += cnt;

        const QByteArray mPath("plugin.json");
        QByteArray lb(2, '\0');
        lb[0] = char(mPath.size());
        archive += lb;
        archive += mPath;
        QByteArray sb(4, '\0');
        put32(sb, 0, quint32(m.toUtf8().size()));
        archive += sb;
        archive += m.toUtf8();

        const QByteArray bPath("big.bin");
        lb = QByteArray(2, '\0');
        lb[0] = char(bPath.size());
        archive += lb;
        archive += bPath;
        QByteArray bigSize(4, '\0');
        put32(bigSize, 0, 128u * 1024 * 1024 + 1);
        archive += bigSize;

        const QString path = dir + QStringLiteral("/single-over.xprplugin");
        writeFile(path, makePackageFromArchive(QStringLiteral("big"), QStringLiteral("大"),
                                               QStringLiteral("1.0.0"), m.toUtf8(), archive, 2));
        QString id, err;
        CHECK(!PluginPackage::install(path, dir + QStringLiteral("/ExPlugin"), false, &id, &err));
        CHECK(err.contains(QStringLiteral("单文件上限")));
    }
}

static void testCaseInsensitiveDuplicate()
{
    const QString dir = tmpBase(QStringLiteral("casedup"));
    const QString pkg = dir + QStringLiteral("/dup.xprplugin");
    const QString m = manifestJson(QStringLiteral("demo"), QStringLiteral("演示"), QStringLiteral("1.0.0"));
    const QList<QPair<QString, QByteArray>> files = {
        {QStringLiteral("plugin.json"), m.toUtf8()},
        {QStringLiteral("PLUGIN.JSON"), QByteArray("{}")},
    };
    writeFile(pkg, makePackage(QStringLiteral("demo"), QStringLiteral("演示"), QStringLiteral("1.0.0"), files));
    QString id, err;
    CHECK(!PluginPackage::install(pkg, dir + QStringLiteral("/ExPlugin"), false, &id, &err));
    CHECK(err.contains(QStringLiteral("重复")) || err.contains(QStringLiteral("大小写")));
    CHECK(!QFile::exists(dir + QStringLiteral("/ExPlugin/demo/plugin.json")));

    // 大小写混写的文件/目录冲突：A.txt 与 a.txt/inner.txt
    const QString pkg2 = dir + QStringLiteral("/conflict.xprplugin");
    writeFile(pkg2, makePackage(QStringLiteral("demo"), QStringLiteral("演示"), QStringLiteral("1.0.0"),
                                {{QStringLiteral("plugin.json"), m.toUtf8()},
                                 {QStringLiteral("A.txt"), QByteArray("x")},
                                 {QStringLiteral("a.txt/inner.txt"), QByteArray("y")}}));
    QString id2, err2;
    CHECK(!PluginPackage::install(pkg2, dir + QStringLiteral("/ExPlugin"), false, &id2, &err2));
    CHECK(err2.contains(QStringLiteral("路径冲突")));
}

static void testWindowsNameRules()
{
    CHECK(PluginPackage::isSafeRelativePath(QStringLiteral("a.txt")));
    CHECK(!PluginPackage::isSafeRelativePath(QStringLiteral("CON")));
    CHECK(!PluginPackage::isSafeRelativePath(QStringLiteral("sub/con.txt")));
    CHECK(!PluginPackage::isSafeRelativePath(QStringLiteral("AUX")));
    CHECK(!PluginPackage::isSafeRelativePath(QStringLiteral("COM1")));
    CHECK(!PluginPackage::isSafeRelativePath(QStringLiteral("lpt9.log")));
    CHECK(!PluginPackage::isSafeRelativePath(QStringLiteral("a/b.")));
    CHECK(!PluginPackage::isSafeRelativePath(QStringLiteral("a/b ")));
    CHECK(!PluginPackage::isSafeRelativePath(QStringLiteral("a<b")));
    CHECK(!PluginPackage::isSafeRelativePath(QStringLiteral("a|b")));
    CHECK(PluginPackage::isSafeRelativePath(QStringLiteral("COM10.txt")));
    CHECK(PluginPackage::isSafeRelativePath(QStringLiteral("console.txt")));

    const QString dir = tmpBase(QStringLiteral("reserved"));
    const QString pkg = dir + QStringLiteral("/reserved.xprplugin");
    const QString m = manifestJson(QStringLiteral("demo"), QStringLiteral("演示"), QStringLiteral("1.0.0"));
    writeFile(pkg, makePackage(QStringLiteral("demo"), QStringLiteral("演示"), QStringLiteral("1.0.0"),
                               {{QStringLiteral("plugin.json"), m.toUtf8()},
                                {QStringLiteral("sub/CON.txt"), QByteArray("x")}}));
    QString id, err;
    CHECK(!PluginPackage::install(pkg, dir + QStringLiteral("/ExPlugin"), false, &id, &err));
    CHECK(err.contains(QStringLiteral("不安全路径")));
}

static void testServerPackageRejected()
{
    const QString dir = tmpBase(QStringLiteral("serverpkg"));
    const QString pkg = dir + QStringLiteral("/srv.xprplugin");
    const QString m = manifestJson(QStringLiteral("srv"), QStringLiteral("服务端"), QStringLiteral("1.0.0"));
    const QByteArray archive = makeArchive({{QStringLiteral("server-plugin.json"), m.toUtf8()}});
    writeFile(pkg, makePackageFromArchive(QStringLiteral("srv"), QStringLiteral("服务端"),
                                          QStringLiteral("1.0.0"), m.toUtf8(), archive, 1, 1));
    QString id, err;
    CHECK(!PluginPackage::install(pkg, dir + QStringLiteral("/ExPlugin"), false, &id, &err));
    CHECK(err.contains(QStringLiteral("服务端插件包")));
}

static void testOverwriteBackupAndStop()
{
    const QString dir = tmpBase(QStringLiteral("backup"));
    const QString base = dir + QStringLiteral("/ExPlugin");
    const QString pkg = dir + QStringLiteral("/demo.xprplugin");

    const QString m1 = manifestJson(QStringLiteral("demo"), QStringLiteral("演示"), QStringLiteral("1.0.0"));
    writeFile(pkg, makePackage(QStringLiteral("demo"), QStringLiteral("演示"), QStringLiteral("1.0.0"),
                               {{QStringLiteral("plugin.json"), m1.toUtf8()},
                                {QStringLiteral("old.txt"), QByteArray("old")}}));
    QString id, err;
    CHECK(PluginPackage::install(pkg, base, false, &id, &err));

    // 覆盖：先回调宿主停止插件，再备份旧目录（保留），再替换
    const QString m2 = manifestJson(QStringLiteral("demo"), QStringLiteral("演示"), QStringLiteral("2.0.0"));
    writeFile(pkg, makePackage(QStringLiteral("demo"), QStringLiteral("演示"), QStringLiteral("2.0.0"),
                               {{QStringLiteral("plugin.json"), m2.toUtf8()},
                                {QStringLiteral("new.txt"), QByteArray("new")}}));
    bool stopCalled = false;
    bool oldStillThereAtStop = false;
    bool ok = PluginPackage::install(pkg, base, true, &id, &err,
                                     [&](const QString &sid, QString *) {
                                         stopCalled = true;
                                         oldStillThereAtStop =
                                             QFile::exists(base + QStringLiteral("/demo/old.txt"));
                                         return sid == QStringLiteral("demo");
                                     });
    CHECK(ok);
    CHECK(stopCalled);
    CHECK(oldStillThereAtStop);
    CHECK(QFile::exists(base + QStringLiteral("/demo/new.txt")));
    CHECK(!QFile::exists(base + QStringLiteral("/demo/old.txt")));

    const QString backups = base + QStringLiteral("/.backups");
    QDir bdir(backups);
    const QStringList entries =
        bdir.entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot, QDir::Name);
    CHECK(entries.size() >= 1);
    QString backupDir;
    for (const QString &name : entries) {
        if (name.startsWith(QStringLiteral("demo-"))) backupDir = backups + '/' + name;
    }
    CHECK(!backupDir.isEmpty());
    if (!backupDir.isEmpty()) {
        CHECK(QFile::exists(backupDir + QStringLiteral("/old.txt")));
        CHECK(QFile::exists(backupDir + QStringLiteral("/plugin.json")));
    }

    // 停止回调返回 false：中止覆盖，旧目录原样且不新增备份
    const int before = entries.size();
    const bool refused = PluginPackage::install(pkg, base, true, &id, &err,
        [](const QString &, QString *e) {
            if (e) *e = QStringLiteral("插件仍在运行");
            return false;
        });
    CHECK(!refused);
    CHECK(err.contains(QStringLiteral("仍在运行")));
    CHECK(QFile::exists(base + QStringLiteral("/demo/new.txt")));
    CHECK_EQ(bdir.entryList(QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot, QDir::Name).size(),
             before);
}

int runPluginPackageTests()
{
    testValidInstall();
    testBadMagic();
    testHeaderCrcCorrupt();
    testPayloadTamper();
    testPathTraversal();
    testMissingManifest();
    testOverwritePolicy();
    testSafePathRules();
    testInputLimits();
    testCaseInsensitiveDuplicate();
    testWindowsNameRules();
    testServerPackageRejected();
    testOverwriteBackupAndStop();
    testRealHubPackage();

    std::printf("[pluginpackage] 通过 %d 项，失败 %d 项\n", g_pass, g_fail);
    return g_fail;
}
