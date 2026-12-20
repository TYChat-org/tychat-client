#include "core/PluginPackage.h"
#include "core/Ed25519.h"

#include <windows.h>
#include <bcrypt.h>

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QUuid>

namespace tychat {

namespace {

constexpr int kHeaderSize = 384;
constexpr quint32 kFormatVersion = 1;
constexpr quint32 kArchiveVersion = 1;

// 输入上限（与 docs/xprplugin-format.md 一致；读取方先检查上限再分配/解压）
constexpr quint64 kMaxPayloadBytes = 256ull * 1024 * 1024;   // 256 MiB
constexpr quint64 kMaxArchiveBytes = 256ull * 1024 * 1024;   // 256 MiB（总解压量）
constexpr quint32 kMaxFileCount = 20000;
constexpr quint64 kMaxSingleFileBytes = 128ull * 1024 * 1024; // 128 MiB

QByteArray magicBytes()
{
    return QByteArray("XPRPLUG\0", 8);
}

QByteArray archiveMagicBytes()
{
    return QByteArray("XARCH1\0\0", 8);
}

quint32 le32(const QByteArray &b, int off)
{
    return quint32(quint8(b.at(off))) | (quint32(quint8(b.at(off + 1))) << 8) |
           (quint32(quint8(b.at(off + 2))) << 16) | (quint32(quint8(b.at(off + 3))) << 24);
}

quint64 le64(const QByteArray &b, int off)
{
    return quint64(le32(b, off)) | (quint64(le32(b, off + 4)) << 32);
}

quint16 le16(const QByteArray &b, int off)
{
    return quint16(quint8(b.at(off))) | (quint16(quint8(b.at(off + 1))) << 8);
}

QString fixedString(const QByteArray &b, int off, int len)
{
    QByteArray slice = b.mid(off, len);
    const int nul = slice.indexOf('\0');
    if (nul >= 0) slice.truncate(nul);
    return QString::fromUtf8(slice);
}

QByteArray sha256(const QByteArray &data)
{
    return QCryptographicHash::hash(data, QCryptographicHash::Sha256);
}

quint32 crc32(const QByteArray &b, int len)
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

// flags bit1：payload = IV(16) || AES-256-CBC(PKCS7(zlib 流))。
// 密钥 = SHA-256("TYChat/XPRPLUG/v1/7f3a9c2e5b1d4f80")（与 sdk/xprpack.cjs、安装器一致）。
// 这是混淆级保护（密钥内置），不是安全边界。用 Windows CNG BCrypt 解密（客户端仅 Windows）。
bool decryptPayloadAesCbc(const QByteArray &payload, QByteArray *out, QString *error)
{
    if (payload.size() < 32 || ((payload.size() - 16) % 16) != 0) {
        if (error) *error = QStringLiteral("加密 payload 长度非法（需要 IV 16 字节 + AES-CBC 密文）");
        return false;
    }
    const QByteArray iv = payload.left(16);
    const QByteArray ct = payload.mid(16);
    const QByteArray key = QCryptographicHash::hash(
        QByteArrayLiteral("TYChat/XPRPLUG/v1/7f3a9c2e5b1d4f80"), QCryptographicHash::Sha256);
    if (key.size() != 32) {
        if (error) *error = QStringLiteral("内部错误：派生解密密钥失败");
        return false;
    }
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_KEY_HANDLE hKey = nullptr;
    bool ok = false;
    do {
        if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_AES_ALGORITHM, nullptr, 0) < 0) break;
        if (BCryptSetProperty(hAlg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_CBC,
                              sizeof(BCRYPT_CHAIN_MODE_CBC), 0) < 0) break;
        if (BCryptGenerateSymmetricKey(hAlg, &hKey, nullptr, 0, (PUCHAR)key.constData(),
                                       (ULONG)key.size(), 0) < 0) break;
        QByteArray plain;
        plain.resize(ct.size());
        ULONG got = 0;
        const NTSTATUS st = BCryptDecrypt(hKey, (PUCHAR)ct.constData(), (ULONG)ct.size(), nullptr,
                                          (PUCHAR)iv.constData(), (ULONG)iv.size(),
                                          (PUCHAR)plain.data(), (ULONG)plain.size(),
                                          &got, BCRYPT_BLOCK_PADDING);
        if (st < 0) break;
        plain.resize(int(got));
        *out = plain;
        ok = true;
    } while (false);
    if (hKey) BCryptDestroyKey(hKey);
    if (hAlg) BCryptCloseAlgorithmProvider(hAlg, 0);
    if (!ok && error) *error = QStringLiteral("payload 解密失败（加密格式或密钥不匹配）");
    return ok;
}

bool isValidId(const QString &id)
{
    if (id.isEmpty() || id.size() > 64) return false;
    for (const QChar &c : id) {
        if (!c.isLetterOrNumber() && c != QLatin1Char('-') && c != QLatin1Char('_')) return false;
    }
    return true;
}

void setError(QString *error, const QString &msg)
{
    if (error) *error = msg;
}

bool isReservedDeviceName(const QString &seg)
{
    QString base = seg.section(QLatin1Char('.'), 0, 0);
    while (!base.isEmpty() &&
           (base.endsWith(QLatin1Char(' ')) || base.endsWith(QLatin1Char('.')))) {
        base.chop(1);
    }
    base = base.toUpper();
    static const char *const kNames[] = {
        "CON", "PRN", "AUX", "NUL",
        "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9",
        "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9",
    };
    for (const char *n : kNames) {
        if (base == QLatin1String(n)) return true;
    }
    return false;
}

bool isValidPathSegment(const QString &s)
{
    if (s.isEmpty() || s == QLatin1String(".") || s == QLatin1String("..")) return false;
    if (s.endsWith(QLatin1Char('.')) || s.endsWith(QLatin1Char(' '))) return false;
    for (const QChar &c : s) {
        const ushort u = c.unicode();
        if (u < 0x20) return false;
        if (u == '<' || u == '>' || u == '"' || u == '|' || u == '?' || u == '*') return false;
    }
    return !isReservedDeviceName(s);
}

/** 唯一备份目录名：<backupRoot>/<id>-yyyyMMdd-HHmmss（同秒冲突接毫秒/数字，不插额外连字符） */
QString uniqueBackupPath(const QString &backupRoot, const QString &id)
{
    const QDateTime now = QDateTime::currentDateTime();
    QString name = QStringLiteral("%1-%2").arg(id, now.toString(QStringLiteral("yyyyMMdd-HHmmss")));
    QString path = backupRoot + QLatin1Char('/') + name;
    if (QFileInfo::exists(path)) {
        name = QStringLiteral("%1-%2").arg(id, now.toString(QStringLiteral("yyyyMMdd-HHmmsszzz")));
        path = backupRoot + QLatin1Char('/') + name;
        int n = 2;
        while (QFileInfo::exists(path)) {
            path = backupRoot + QLatin1Char('/') + name + QString::number(n);
            ++n;
        }
    }
    return path;
}

bool copyDirRecursive(const QString &from, const QString &to)
{
    QDir src(from);
    if (!src.exists()) return false;
    if (!QDir().mkpath(to)) return false;

    const QFileInfoList items =
        src.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden);
    for (const QFileInfo &e : items) {
        const QString dst = to + QLatin1Char('/') + e.fileName();
        if (e.isDir()) {
            if (!copyDirRecursive(e.absoluteFilePath(), dst)) return false;
        } else {
            QFile::remove(dst);
            if (!QFile::copy(e.absoluteFilePath(), dst)) return false;
        }
    }
    return true;
}

} // namespace

bool PluginPackage::isSafeRelativePath(const QString &path)
{
    if (path.isEmpty() || path.toUtf8().size() > 1024) return false;
    if (path.startsWith(QLatin1Char('/')) || path.contains(QLatin1Char('\\')) ||
        path.contains(QLatin1Char(':'))) {
        return false;
    }

    const QStringList segs = path.split(QLatin1Char('/'));
    for (const QString &s : segs) {
        if (!isValidPathSegment(s)) return false;
    }
    return true;
}

bool PluginPackage::readHeader(const QString &path, PluginPackageHeader *out, QString *error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        setError(error, QStringLiteral("无法打开文件：%1").arg(path));
        return false;
    }

    const qint64 fileSize = f.size();
    if (fileSize < kHeaderSize) {
        setError(error, QStringLiteral("文件太小（%1 字节，至少需要 %2）").arg(fileSize).arg(kHeaderSize));
        return false;
    }

    const QByteArray h = f.read(kHeaderSize);
    if (h.size() != kHeaderSize) {
        setError(error, QStringLiteral("读取头部失败"));
        return false;
    }

    if (h.mid(0, 8) != magicBytes()) {
        setError(error, QStringLiteral("不是 .xprplugin 文件（magic 不匹配）"));
        return false;
    }

    const quint32 formatVersion = le32(h, 8);
    if (formatVersion != kFormatVersion) {
        setError(error, QStringLiteral("不支持的格式版本：%1（当前只支持 %2）").arg(formatVersion).arg(kFormatVersion));
        return false;
    }
    if (le32(h, 12) != quint32(kHeaderSize)) {
        setError(error, QStringLiteral("headerSize 不是 %1").arg(kHeaderSize));
        return false;
    }
    if (le32(h, 24) != quint32(kHeaderSize)) {
        setError(error, QStringLiteral("payloadOffset 不是 %1").arg(kHeaderSize));
        return false;
    }

    const quint32 wantedCrc = le32(h, 268);
    const quint32 actualCrc = crc32(h, 268);
    if (wantedCrc != actualCrc) {
        setError(error, QStringLiteral("头部 CRC-32 不匹配（文件已损坏或被改动）"));
        return false;
    }

    const quint64 payloadSize = le64(h, 28);
    if (payloadSize > kMaxPayloadBytes) {
        setError(error, QStringLiteral("payloadSize 超过上限（%1 字节）：%2")
                            .arg(kMaxPayloadBytes)
                            .arg(payloadSize));
        return false;
    }
    if (quint64(kHeaderSize) + payloadSize > quint64(fileSize)) {
        setError(error, QStringLiteral("payload 越界（头部声明 %1 字节，实际文件只有 %2）")
                            .arg(payloadSize)
                            .arg(fileSize));
        return false;
    }
    const quint32 archiveSize = le32(h, 20);
    const quint32 fileCount = le32(h, 264);
    if (quint64(archiveSize) > kMaxArchiveBytes) {
        setError(error, QStringLiteral("archiveSize 超过上限（%1 字节）：%2")
                            .arg(kMaxArchiveBytes)
                            .arg(archiveSize));
        return false;
    }
    if (fileCount > kMaxFileCount) {
        setError(error, QStringLiteral("fileCount 超过上限（%1）：%2").arg(kMaxFileCount).arg(fileCount));
        return false;
    }

    PluginPackageHeader hdr;
    hdr.formatVersion = formatVersion;
    hdr.flags = le32(h, 16);
    hdr.archiveSize = archiveSize;
    hdr.payloadSize = payloadSize;
    hdr.payloadSha256 = h.mid(36, 32);
    hdr.pluginId = fixedString(h, 72, 64);
    hdr.pluginName = fixedString(h, 136, 64);
    hdr.pluginVersion = fixedString(h, 200, 32);
    hdr.manifestSha256 = h.mid(232, 32);
    hdr.fileCount = fileCount;
    hdr.headerCrc32 = wantedCrc;

    if (!isValidId(hdr.pluginId)) {
        setError(error, QStringLiteral("头部 pluginId 非法：%1").arg(hdr.pluginId));
        return false;
    }

    // ---- 可选发布者签名（reserved 区：XSIG | alg=1(Ed25519) | pad3 | pub32(280) | sig64(312) | pad8）----
    // 签名输入 = 整个文件字节，但 reserved 112 字节（272..383）清零。未签名（无 XSIG）仍合法（兼容旧包）。
    if (h.mid(272, 4) == QByteArrayLiteral("XSIG")) {
        hdr.signaturePresent = true;
        const quint8 alg = quint8(h.at(276));
        hdr.publisherPublicKeyHex = QString::fromLatin1(h.mid(280, 32).toHex());
        hdr.publisherKeyId = QString::fromLatin1(
            QCryptographicHash::hash(h.mid(280, 32), QCryptographicHash::Sha256).toHex().left(16));
        if (alg != 1) {
            hdr.signatureValid = false;
            hdr.signatureError = QStringLiteral("不支持的签名算法：%1").arg(alg);
        } else {
            QFile vf(path);
            if (!vf.open(QIODevice::ReadOnly)) {
                hdr.signatureValid = false;
                hdr.signatureError = QStringLiteral("无法读取文件进行签名验证");
            } else {
                const QByteArray all = vf.readAll();
                if (all.size() < 384) {
                    hdr.signatureValid = false;
                    hdr.signatureError = QStringLiteral("文件太小，无法验证签名");
                } else {
                    QByteArray msg = all;
                    for (int i = 272; i < 384; ++i) msg[i] = 0;
                    const bool ok = ed25519Verify(h.mid(280, 32), msg, h.mid(312, 64));
                    hdr.signatureValid = ok;
                    if (!ok) hdr.signatureError = QStringLiteral("签名验证失败（包内容被改动，或不是该发布者签发的）");
                }
            }
        }
    }

    if (out) *out = hdr;
    return true;
}

bool PluginPackage::install(const QString &packagePath, const QString &pluginBaseDir, bool overwrite,
                            QString *installedId, QString *error,
                            const std::function<bool(const QString &id, QString *error)> &stopRunning)
{
    PluginPackageHeader hdr;
    if (!readHeader(packagePath, &hdr, error)) return false;

    // 客户端安装路径只接受客户端插件包（flags bit0 = 0）；服务端包交给安装管理器
    if ((hdr.flags & 1u) != 0) {
        setError(error, QStringLiteral("这是服务端插件包，不能在客户端安装"));
        return false;
    }

    // 带签名但验签失败：拒绝安装（未签名包仍允许，兼容旧包）
    if (hdr.signaturePresent && !hdr.signatureValid) {
        setError(error, QStringLiteral("签名无效（包可能被篡改或不是该发布者签发的），拒绝安装：%1").arg(hdr.signatureError));
        return false;
    }

    QFile f(packagePath);
    if (!f.open(QIODevice::ReadOnly)) {
        setError(error, QStringLiteral("无法打开文件：%1").arg(packagePath));
        return false;
    }
    if (!f.seek(kHeaderSize)) {
        setError(error, QStringLiteral("定位 payload 失败"));
        return false;
    }
    const QByteArray payload = f.read(qint64(hdr.payloadSize));
    f.close();
    if (quint64(payload.size()) != hdr.payloadSize) {
        setError(error, QStringLiteral("读取 payload 不完整"));
        return false;
    }

    if (sha256(payload) != hdr.payloadSha256) {
        setError(error, QStringLiteral("payload SHA-256 不匹配（文件已损坏或被篡改）"));
        return false;
    }

    // flags bit1=1：payload 是 IV(16) + AES-256-CBC 密文（解出 zlib 流）；bit1=0：payload 直接是 zlib 流。
    QByteArray zStream = payload;
    if ((hdr.flags & 2u) != 0) {
        if (!decryptPayloadAesCbc(payload, &zStream, error)) return false;
    }

    // qUncompress 的输入约定：4 字节大端解压后大小 + zlib 流
    QByteArray z;
    z.reserve(4 + zStream.size());
    const quint32 n = hdr.archiveSize;
    z.append(char((n >> 24) & 0xff));
    z.append(char((n >> 16) & 0xff));
    z.append(char((n >> 8) & 0xff));
    z.append(char(n & 0xff));
    z.append(zStream);

    const QByteArray archive = qUncompress(z);
    if (archive.isEmpty() || quint32(archive.size()) != hdr.archiveSize) {
        setError(error, QStringLiteral("解压失败或大小不符（期望 %1 字节，得到 %2）")
                            .arg(hdr.archiveSize)
                            .arg(archive.size()));
        return false;
    }

    // ---- 解析 XARCH1 归档 ----
    if (archive.size() < 12 || archive.mid(0, 8) != archiveMagicBytes()) {
        setError(error, QStringLiteral("归档头非法"));
        return false;
    }
    const quint32 count = le32(archive, 8);
    if (count != hdr.fileCount) {
        setError(error, QStringLiteral("文件数与头部不一致（头 %1，归档 %2）").arg(hdr.fileCount).arg(count));
        return false;
    }

    struct Entry
    {
        QString path;
        QByteArray data;
    };
    QList<Entry> entries;
    entries.reserve(int(count));

    QSet<QString> seen; // 大小写折叠后的路径 key
    int pos = 12;

    for (quint32 i = 0; i < count; ++i) {
        if (pos + 2 > archive.size()) {
            setError(error, QStringLiteral("归档被截断（条目 %1）").arg(i));
            return false;
        }
        const quint16 pathLen = le16(archive, pos);
        pos += 2;
        if (pathLen == 0 || pathLen > 1024 || pos + pathLen + 4 > archive.size()) {
            setError(error, QStringLiteral("归档条目 %1 路径非法或越界").arg(i));
            return false;
        }
        const QByteArray relRaw = archive.mid(pos, pathLen);
        pos += pathLen;
        const QString rel = QString::fromUtf8(relRaw);
        if (rel.toUtf8() != relRaw) {
            setError(error, QStringLiteral("归档条目 %1 路径不是合法 UTF-8").arg(i));
            return false;
        }

        const quint32 size = le32(archive, pos);
        pos += 4;
        if (quint64(size) > kMaxSingleFileBytes) {
            setError(error, QStringLiteral("归档条目 %1 超过单文件上限（%2 字节）：%3")
                                .arg(i)
                                .arg(kMaxSingleFileBytes)
                                .arg(size));
            return false;
        }
        if (quint64(pos) + size > quint64(archive.size())) {
            setError(error, QStringLiteral("归档条目 %1 数据越界").arg(i));
            return false;
        }
        const QByteArray data = archive.mid(pos, int(size));
        pos += int(size);

        if (!isSafeRelativePath(rel)) {
            setError(error, QStringLiteral("归档包含不安全路径：%1").arg(rel));
            return false;
        }
        const QString key = rel.toCaseFolded();
        if (seen.contains(key)) {
            setError(error, QStringLiteral("归档包含重复或大小写冲突的路径：%1").arg(rel));
            return false;
        }
        seen.insert(key);
        entries.append({rel, data});
    }

    if (pos != archive.size()) {
        setError(error, QStringLiteral("归档尾部有多余数据"));
        return false;
    }

    // 路径冲突：a 是文件，同时又有 a/b
    for (const Entry &e : entries) {
        const QStringList segs = e.path.split(QLatin1Char('/'));
        for (int i = 1; i < segs.size(); ++i) {
            if (seen.contains(segs.mid(0, i).join(QLatin1Char('/')).toCaseFolded())) {
                setError(error, QStringLiteral("路径冲突：%1").arg(e.path));
                return false;
            }
        }
    }

    // ---- plugin.json 与清单校验 ----
    QByteArray manifest;
    bool hasManifest = false;
    for (const Entry &e : entries) {
        if (e.path == QLatin1String("plugin.json")) {
            manifest = e.data;
            hasManifest = true;
            break;
        }
    }
    if (!hasManifest) {
        setError(error, QStringLiteral("包内缺少 plugin.json"));
        return false;
    }
    if (sha256(manifest) != hdr.manifestSha256) {
        setError(error, QStringLiteral("plugin.json 的 SHA-256 与头部不一致"));
        return false;
    }

    QJsonParseError jerr{};
    const QJsonDocument doc = QJsonDocument::fromJson(manifest, &jerr);
    if (jerr.error != QJsonParseError::NoError || !doc.isObject()) {
        setError(error, QStringLiteral("plugin.json 不是合法 JSON"));
        return false;
    }
    const QString innerId = doc.object().value(QStringLiteral("id")).toString();
    if (innerId != hdr.pluginId) {
        setError(error, QStringLiteral("plugin.json 的 id（%1）与头部（%2）不一致")
                            .arg(innerId, hdr.pluginId));
        return false;
    }

    // ---- 写 staging，再整体替换 ----
    const QString id = hdr.pluginId;
    QDir base(pluginBaseDir);
    QDir().mkpath(pluginBaseDir);

    const QString token = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QString staging = base.absoluteFilePath(QStringLiteral(".staging-%1").arg(token));

    auto cleanup = [&] { QDir(staging).removeRecursively(); };

    for (const Entry &e : entries) {
        const QString target = QStringLiteral("%1/%2").arg(staging, e.path);
        const QString parent = QFileInfo(target).absolutePath();
        if (!QDir().mkpath(parent)) {
            setError(error, QStringLiteral("无法创建目录：%1").arg(parent));
            cleanup();
            return false;
        }
        QFile out(target);
        if (!out.open(QIODevice::WriteOnly) || out.write(e.data) != e.data.size()) {
            setError(error, QStringLiteral("写入失败：%1").arg(e.path));
            cleanup();
            return false;
        }
        out.close();
    }

    const QString finalDir = base.absoluteFilePath(id);
    QString oldDir;

    if (QFileInfo::exists(finalDir)) {
        if (!overwrite) {
            cleanup();
            setError(error, QStringLiteral("插件 %1 已存在").arg(id));
            return false;
        }

        // 覆盖前先让宿主停止运行中的同 id 插件（回调未提供时由调用方保证）
        if (stopRunning) {
            QString stopErr;
            if (!stopRunning(id, &stopErr)) {
                cleanup();
                setError(error, stopErr.isEmpty()
                                    ? QStringLiteral("无法停止运行中的插件：%1").arg(id)
                                    : stopErr);
                return false;
            }
        }

        // 按格式文档 §3 先备份旧目录到 <插件根>/.backups/<id>-<时间戳>（保留）
        const QString backupRoot = pluginBaseDir + QStringLiteral("/.backups");
        if (!QDir().mkpath(backupRoot)) {
            cleanup();
            setError(error, QStringLiteral("无法创建备份目录：%1").arg(backupRoot));
            return false;
        }
        const QString backupPath = uniqueBackupPath(backupRoot, id);
        if (!copyDirRecursive(finalDir, backupPath)) {
            QDir(backupPath).removeRecursively();
            cleanup();
            setError(error, QStringLiteral("备份现有插件失败：%1").arg(backupPath));
            return false;
        }

        oldDir = QStringLiteral("%1.old-%2").arg(finalDir, token);
        if (!QDir().rename(finalDir, oldDir)) {
            cleanup();
            setError(error, QStringLiteral("无法挪开已有插件目录：%1").arg(finalDir));
            return false;
        }
    }

    if (!QDir().rename(staging, finalDir)) {
        cleanup();
        if (!oldDir.isEmpty()) QDir().rename(oldDir, finalDir);
        setError(error, QStringLiteral("无法安装到 %1").arg(finalDir));
        return false;
    }

    if (!oldDir.isEmpty()) QDir(oldDir).removeRecursively();

    if (installedId) *installedId = id;
    return true;
}

} // namespace tychat
