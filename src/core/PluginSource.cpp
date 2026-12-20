// 客户端插件源：读取 index.json（本地目录/文件或 http(s)）、检查更新、下载/校验/安装、回滚。
// 校验链路：PluginPackage::readHeader（验签）+ PublisherTrust + PluginPackage::install（结构校验/加密解密/备份）。

#include "core/PluginSource.h"

#include "core/PluginPackage.h"
#include "core/PluginManager.h"
#include "core/PublisherTrust.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSettings>
#include <QTimer>
#include <QUrl>
#include <QUuid>

namespace tychat {
namespace PluginSource {

namespace {

bool httpFetch(const QUrl &url, QByteArray *out, QString *error, int timeoutMs = 30000)
{
    QNetworkAccessManager nam;
    QNetworkRequest req(url);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    QNetworkReply *reply = nam.get(req);
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(timeoutMs);
    loop.exec();
    if (reply->isRunning()) {
        reply->abort();
        if (error) *error = QStringLiteral("请求超时：%1").arg(url.toString());
        reply->deleteLater();
        return false;
    }
    if (reply->error() != QNetworkReply::NoError) {
        if (error) *error = QStringLiteral("下载失败（%1）：%2").arg(url.toString(), reply->errorString());
        reply->deleteLater();
        return false;
    }
    *out = reply->readAll();
    reply->deleteLater();
    return true;
}

bool isUrl(const QString &s)
{
    return s.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive)
        || s.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive);
}

// 源定位：返回 index 的位置与包文件的基准（目录或 URL 基）
struct SourceLoc
{
    bool isUrl = false;
    QString base;      // 本地目录 或 URL（末尾无 /）
    QString indexPath; // 本地 index.json 路径 或 URL
};

SourceLoc locate(const QString &source)
{
    SourceLoc loc;
    const QString s = source.trimmed();
    if (isUrl(s)) {
        loc.isUrl = true;
        if (s.endsWith(QStringLiteral("/index.json"), Qt::CaseInsensitive))
            loc.base = s.left(s.size() - QStringLiteral("/index.json").size());
        else
            loc.base = s;
        while (loc.base.endsWith(QLatin1Char('/'))) loc.base.chop(1);
        loc.indexPath = loc.base + QStringLiteral("/index.json");
    } else if (QFileInfo(s).isDir()) {
        loc.base = QDir(s).absolutePath();
        loc.indexPath = loc.base + QStringLiteral("/index.json");
    } else {
        loc.indexPath = QFileInfo(s).absoluteFilePath();
        loc.base = QFileInfo(loc.indexPath).absolutePath();
    }
    return loc;
}

bool readSourceBytes(const SourceLoc &loc, const QString &rel, QByteArray *out, QString *error)
{
    if (loc.isUrl) {
        return httpFetch(QUrl(loc.base + QLatin1Char('/') + rel), out, error);
    }
    const QString path = QDir(loc.base).absoluteFilePath(rel);
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("无法读取源文件：%1").arg(path);
        return false;
    }
    *out = f.readAll();
    return true;
}

bool copyDirRecursive(const QString &from, const QString &to)
{
    QDir src(from);
    if (!src.exists()) return false;
    if (!QDir().mkpath(to)) return false;
    QDirIterator it(from, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        const QString rel = src.relativeFilePath(path);
        const QString dst = to + QLatin1Char('/') + rel;
        if (QFileInfo(path).isDir()) {
            if (!QDir().mkpath(dst)) return false;
        } else {
            if (!QDir().mkpath(QFileInfo(dst).absolutePath())) return false;
            if (QFile::exists(dst) && !QFile::remove(dst)) return false;
            if (!QFile::copy(path, dst)) return false;
        }
    }
    return true;
}

QString readVersion(const QString &pluginDir)
{
    QFile f(pluginDir + QStringLiteral("/plugin.json"));
    if (!f.open(QIODevice::ReadOnly)) return QString();
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) return QString();
    return doc.object().value(QStringLiteral("version")).toString();
}

} // namespace

QString baseDir()
{
    return PluginManager::pluginDirOf(QCoreApplication::applicationDirPath());
}

QString sourceUrl()
{
    QSettings s;
    return s.value(QStringLiteral("pluginSource/url")).toString();
}

void setSourceUrl(const QString &source)
{
    QSettings s;
    s.setValue(QStringLiteral("pluginSource/url"), source.trimmed());
    s.sync();
}

bool fetchIndex(const QString &source, QList<IndexEntry> *out, QString *error)
{
    out->clear();
    const SourceLoc loc = locate(source);
    QByteArray bytes;
    if (loc.isUrl) {
        if (!httpFetch(QUrl(loc.indexPath), &bytes, error)) return false;
    } else {
        QFile f(loc.indexPath);
        if (!f.open(QIODevice::ReadOnly)) {
            if (error) *error = QStringLiteral("无法读取 %1").arg(loc.indexPath);
            return false;
        }
        bytes = f.readAll();
    }
    QJsonParseError jerr{};
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &jerr);
    if (jerr.error != QJsonParseError::NoError || !doc.isObject()) {
        if (error) *error = QStringLiteral("index.json 不是合法 JSON");
        return false;
    }
    const QJsonValue pv = doc.object().value(QStringLiteral("plugins"));
    if (!pv.isArray()) {
        if (error) *error = QStringLiteral("index.json 缺少 plugins 数组");
        return false;
    }
    for (const QJsonValue &v : pv.toArray()) {
        const QJsonObject o = v.toObject();
        IndexEntry e;
        e.id = o.value(QStringLiteral("id")).toString();
        e.version = o.value(QStringLiteral("version")).toString();
        e.file = o.value(QStringLiteral("file")).toString();
        if (!e.id.isEmpty()) out->append(e);
    }
    return true;
}

bool checkUpdates(const QString &source, QList<UpdateInfo> *out, QString *error)
{
    out->clear();
    QList<IndexEntry> entries;
    if (!fetchIndex(source, &entries, error)) return false;
    const QString base = baseDir();
    for (const IndexEntry &e : entries) {
        UpdateInfo u;
        u.id = e.id;
        u.remoteVersion = e.version;
        u.file = e.file;
        u.localVersion = readVersion(base + QLatin1Char('/') + e.id);
        u.hasUpdate = u.localVersion.isEmpty() || u.localVersion != u.remoteVersion;
        out->append(u);
    }
    return true;
}

bool updateFromSource(const QString &id, const QString &source, QString *installedVersionOut, QString *error,
                      const std::function<bool(const QString &, QString *)> &stopRunning)
{
    QList<IndexEntry> entries;
    if (!fetchIndex(source, &entries, error)) return false;
    const IndexEntry *pick = nullptr;
    for (const IndexEntry &e : entries) {
        if (e.id == id) pick = &e; // 取源里最后一条该 id 的记录
    }
    if (!pick) {
        if (error) *error = QStringLiteral("源里没有插件：%1").arg(id);
        return false;
    }
    if (pick->file.isEmpty()) {
        if (error) *error = QStringLiteral("index.json 中 %1 缺少 file").arg(id);
        return false;
    }
    const SourceLoc loc = locate(source);
    QByteArray pkg;
    if (!readSourceBytes(loc, pick->file, &pkg, error)) return false;

    const QString tmpDir = baseDir() + QStringLiteral("/.update-tmp");
    QDir().mkpath(tmpDir);
    const QString tmpPath = tmpDir + QLatin1Char('/') + QUuid::createUuid().toString(QUuid::WithoutBraces)
                          + QStringLiteral(".xprplugin");
    {
        QFile f(tmpPath);
        if (!f.open(QIODevice::WriteOnly) || f.write(pkg) != pkg.size()) {
            if (error) *error = QStringLiteral("无法写入临时插件包：%1").arg(tmpPath);
            QFile::remove(tmpPath);
            return false;
        }
    }
    auto fail = [&](const QString &msg) {
        QFile::remove(tmpPath);
        if (error) *error = msg;
        return false;
    };

    PluginPackageHeader hdr;
    QString err;
    if (!PluginPackage::readHeader(tmpPath, &hdr, &err)) {
        return fail(QStringLiteral("插件包无效：%1").arg(err));
    }
    if ((hdr.flags & 1u) != 0) return fail(QStringLiteral("这是服务端插件包，不能在客户端安装"));
    if (!hdr.signaturePresent) return fail(QStringLiteral("源更新必须带有效签名（未签名的包被拒绝）"));
    if (!hdr.signatureValid) return fail(QStringLiteral("签名无效（包可能被篡改）：%1").arg(hdr.signatureError));
    if (!PublisherTrust::isTrusted(hdr.publisherKeyId)) {
        return fail(QStringLiteral("发布者尚未受信任（%1）：请先用「安装插件包…」安装并选择信任此发布者")
                        .arg(hdr.publisherKeyId));
    }
    const QString prevPublisher = PublisherTrust::installedPublisher(id);
    if (!prevPublisher.isEmpty() && prevPublisher != hdr.publisherKeyId) {
        return fail(QStringLiteral("发布者不一致（本地 %1，源 %2）：拒绝更新").arg(prevPublisher, hdr.publisherKeyId));
    }
    const QString curVersion = readVersion(baseDir() + QLatin1Char('/') + id);
    if (!curVersion.isEmpty() && curVersion == pick->version) {
        QFile::remove(tmpPath);
        if (installedVersionOut) *installedVersionOut = curVersion;
        if (error) *error = QStringLiteral("已是最新版本：%1 %2").arg(id, curVersion);
        return true;
    }
    QString installedId;
    const bool ok = PluginPackage::install(tmpPath, baseDir(), true, &installedId, &err, stopRunning);
    QFile::remove(tmpPath);
    if (!ok) {
        if (error) *error = err;
        return false;
    }
    PublisherTrust::rememberPluginPublisher(id, hdr.publisherKeyId);
    if (installedVersionOut) *installedVersionOut = readVersion(baseDir() + QLatin1Char('/') + id);
    return true;
}

QString installedVersion(const QString &id)
{
    return readVersion(baseDir() + QLatin1Char('/') + id);
}

bool rollbackPlugin(const QString &id, QString *restoredVersion, QString *error,
                    const std::function<bool(const QString &, QString *)> &stopRunning)
{
    const QString base = baseDir();
    const QString backupRoot = base + QStringLiteral("/.backups");
    QDir bdir(backupRoot);
    if (!bdir.exists()) {
        if (error) *error = QStringLiteral("没有可回滚的备份：%1").arg(id);
        return false;
    }
    const QString prefix = id + QLatin1Char('-');
    const QStringList dirs = bdir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    QString pick;
    for (const QString &d : dirs) {
        if (d.startsWith(prefix)) pick = d; // 时间戳名按字典序递增：最后一个最新
    }
    if (pick.isEmpty()) {
        if (error) *error = QStringLiteral("没有可回滚的备份：%1").arg(id);
        return false;
    }
    const QString pickPath = backupRoot + QLatin1Char('/') + pick;
    if (!QFileInfo::exists(pickPath + QStringLiteral("/plugin.json"))) {
        if (error) *error = QStringLiteral("备份里没有 plugin.json：%1").arg(pick);
        return false;
    }
    if (stopRunning) {
        QString stopErr;
        if (!stopRunning(id, &stopErr)) {
            if (error) *error = stopErr.isEmpty() ? QStringLiteral("无法停止运行中的插件：%1").arg(id) : stopErr;
            return false;
        }
    }
    const QString token = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QString staging = base + QStringLiteral("/.rollback-staging-") + token;
    const QString finalDir = base + QLatin1Char('/') + id;
    const QString oldDir = base + QStringLiteral("/.rollback-old-") + token;
    if (!copyDirRecursive(pickPath, staging)) {
        QDir(staging).removeRecursively();
        if (error) *error = QStringLiteral("复制备份失败：%1").arg(pick);
        return false;
    }
    // 回滚前把当前版本也备份一份（下次「回滚」可切回当前版本）
    if (QDir(finalDir).exists()) {
        QString newName = QStringLiteral("%1-%2").arg(id, QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")));
        QString newPath = backupRoot + QLatin1Char('/') + newName;
        if (QFileInfo::exists(newPath)) {
            newName = QStringLiteral("%1-%2").arg(id, QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmsszzz")));
            newPath = backupRoot + QLatin1Char('/') + newName;
        }
        int n = 2;
        while (QFileInfo::exists(newPath)) newPath = backupRoot + QLatin1Char('/') + newName + QString::number(n++);
        if (!copyDirRecursive(finalDir, newPath)) {
            QDir(staging).removeRecursively();
            if (error) *error = QStringLiteral("备份当前版本失败：%1").arg(newPath);
            return false;
        }
        if (!QDir().rename(finalDir, oldDir)) {
            QDir(staging).removeRecursively();
            if (error) *error = QStringLiteral("无法挪开当前插件目录：%1").arg(finalDir);
            return false;
        }
    }
    if (!QDir().rename(staging, finalDir)) {
        if (QDir(oldDir).exists()) QDir().rename(oldDir, finalDir);
        QDir(staging).removeRecursively();
        if (error) *error = QStringLiteral("还原备份失败：%1").arg(pick);
        return false;
    }
    if (QDir(oldDir).exists()) QDir(oldDir).removeRecursively();
    if (restoredVersion) *restoredVersion = readVersion(finalDir);
    return true;
}

} // namespace PluginSource
} // namespace tychat
