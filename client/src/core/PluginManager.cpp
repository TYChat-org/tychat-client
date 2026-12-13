#include "core/PluginManager.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QProcess>
#include <QStringList>

namespace tychat {

namespace {

constexpr int kMaxManifestSize = 64 * 1024; // plugin.json 上限 64 KB

bool isValidId(const QString &id)
{
    if (id.isEmpty() || id.size() > 64) return false;
    for (const QChar &c : id) {
        if (!c.isLetterOrNumber() && c != QLatin1Char('-') && c != QLatin1Char('_')) return false;
    }
    return true;
}

} // namespace

PluginManager::PluginManager(QObject *parent)
    : QObject(parent)
{
}

QString PluginManager::pluginDirOf(const QString &appDir)
{
    return QDir(appDir).absoluteFilePath(QStringLiteral("ExPlugin"));
}

bool PluginManager::pluginDirExists(const QString &appDir)
{
    return QFileInfo(pluginDirOf(appDir)).isDir();
}

int PluginManager::scan(const QString &appDir)
{
    m_plugins.clear();

    const QString base = pluginDirOf(appDir);
    QDir dir(base);
    if (!dir.exists()) {
        emit scanned(0);
        return 0;
    }

    const QFileInfoList subs = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &sub : subs) {
        const QString manifest = QDir(sub.absoluteFilePath()).absoluteFilePath(QStringLiteral("plugin.json"));
        if (!QFileInfo::exists(manifest)) continue;

        PluginInfo info = parseManifest(sub.absoluteFilePath(), manifest);
        if (info.valid) m_plugins.append(info);
    }

    emit scanned(int(m_plugins.size()));
    return int(m_plugins.size());
}

PluginInfo PluginManager::parseManifest(const QString &pluginDir, const QString &jsonPath)
{
    PluginInfo info;
    info.dir = pluginDir;

    QFile f(jsonPath);
    if (!f.open(QIODevice::ReadOnly)) return info;

    const QByteArray raw = f.read(kMaxManifestSize);
    f.close();

    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return info;

    const QJsonObject o = doc.object();

    info.id = o.value(QStringLiteral("id")).toString().trimmed();
    info.name = o.value(QStringLiteral("name")).toString().trimmed();
    info.version = o.value(QStringLiteral("version")).toString().trimmed();
    info.type = o.value(QStringLiteral("type")).toString().trimmed();
    info.entry = o.value(QStringLiteral("entry")).toString().trimmed();
    info.description = o.value(QStringLiteral("description")).toString();
    info.author = o.value(QStringLiteral("author")).toString();

    if (!isValidId(info.id)) return info;
    if (info.name.isEmpty()) return info;
    if (info.type.isEmpty()) return info;
    if (info.entry.isEmpty()) return info;

    // entry 必须是插件目录内真实存在的文件，防止清单被篡改成指向别处
    const QString entryAbs = QDir(pluginDir).absoluteFilePath(info.entry);
    const QString canonicalDir = QFileInfo(pluginDir).canonicalFilePath();
    const QString canonicalEntry = QFileInfo(entryAbs).canonicalFilePath();

    if (canonicalEntry.isEmpty()) return info;
    if (!canonicalEntry.startsWith(canonicalDir, Qt::CaseInsensitive)) return info;
    if (!QFileInfo(entryAbs).isFile()) return info;

    info.valid = true;
    return info;
}

bool PluginManager::hasType(const QString &type) const
{
    for (const PluginInfo &p : m_plugins) {
        if (p.type == type) return true;
    }
    return false;
}

PluginInfo PluginManager::findFirst(const QString &type) const
{
    for (const PluginInfo &p : m_plugins) {
        if (p.type == type) return p;
    }
    return PluginInfo();
}

bool PluginManager::launch(const PluginInfo &info, QString *error)
{
    if (!info.valid) {
        if (error) *error = QStringLiteral("插件信息无效");
        return false;
    }

    const QString exe = QDir(info.dir).absoluteFilePath(info.entry);
    if (!QFileInfo::exists(exe)) {
        if (error) *error = QStringLiteral("找不到可执行文件：%1").arg(exe);
        return false;
    }

    QProcess proc;
    proc.setWorkingDirectory(info.dir);
    proc.setProgram(exe);

    // 插件以独立进程启动：主程序退出不影响它
    const bool ok = proc.startDetached();
    if (!ok && error) {
        *error = QStringLiteral("启动失败：%1").arg(exe);
    }
    return ok;
}

} // namespace tychat
