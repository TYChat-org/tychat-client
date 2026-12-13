#include "core/PluginManager.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QProcess>
#include <QStandardPaths>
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
        const QString folderName = sub.fileName();

        // 跳过备份目录与被禁用的插件（目录名加 _disabled_ 前缀）
        if (folderName.startsWith(QLatin1Char('.'))) continue;
        if (folderName.startsWith(QStringLiteral("_disabled_"), Qt::CaseInsensitive)) continue;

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

    info.builtin = (info.type == QLatin1String("builtin"));

    // 内置插件没有独立进程，不要求 entry；其余插件必须有
    if (!info.builtin && info.entry.isEmpty()) return info;

    // ---- ui：菜单项 ----
    const QJsonValue uiVal = o.value(QStringLiteral("ui"));
    if (uiVal.isObject()) {
        const QJsonObject ui = uiVal.toObject();

        const QJsonValue menuVal = ui.value(QStringLiteral("menu"));
        if (menuVal.isArray()) {
            const QJsonArray arr = menuVal.toArray();
            for (const QJsonValue &mv : arr) {
                if (!mv.isObject()) continue;
                const QJsonObject mo = mv.toObject();

                PluginMenuItem item;
                item.label = mo.value(QStringLiteral("label")).toString().trimmed();
                item.action = mo.value(QStringLiteral("action")).toString().trimmed();
                item.target = mo.value(QStringLiteral("target")).toString();

                if (item.action.isEmpty()) item.action = QStringLiteral("launch");
                if (item.label.isEmpty()) continue;
                if (item.label.size() > 64) item.label = item.label.left(64);

                info.menuItems.append(item);
            }
        }

        // ---- ui：侧栏面板 ----
        const QJsonValue panelVal = ui.value(QStringLiteral("panel"));
        if (panelVal.isObject()) {
            const QJsonObject po = panelVal.toObject();
            const QString title = po.value(QStringLiteral("title")).toString().trimmed();
            const QString file = po.value(QStringLiteral("file")).toString().trimmed();

            const QString panelType = po.value(QStringLiteral("type")).toString().trimmed();
            const QString effectiveType = panelType.isEmpty() ? QStringLiteral("html") : panelType;

            if (effectiveType == QLatin1String("plugin-manager")) {
                // 内置面板：由主程序渲染原生界面，不需要文件
                info.panel.title = title.isEmpty() ? info.name : title;
                info.panel.type = effectiveType;
                info.panel.valid = true;
            } else if (!file.isEmpty()) {
                const QString abs = QDir(pluginDir).absoluteFilePath(file);
                if (QFileInfo::exists(abs) && QFileInfo(abs).isFile()) {
                    info.panel.title = title.isEmpty() ? info.name : title;
                    info.panel.file = file;
                    info.panel.absPath = abs;
                    info.panel.type = QStringLiteral("html");
                    info.panel.valid = true;
                }
            }
        }
    }

    // entry 必须是插件目录内真实存在的文件，防止清单被篡改成指向别处
    if (!info.builtin) {
        const QString entryAbs = QDir(pluginDir).absoluteFilePath(info.entry);
        const QString canonicalDir = QFileInfo(pluginDir).canonicalFilePath();
        const QString canonicalEntry = QFileInfo(entryAbs).canonicalFilePath();

        if (canonicalEntry.isEmpty()) return info;
        if (!canonicalEntry.startsWith(canonicalDir, Qt::CaseInsensitive)) return info;
        if (!QFileInfo(entryAbs).isFile()) return info;
    }

    info.valid = true;
    return info;
}

QString PluginManager::expandPath(const QString &path)
{
    QString out = path;

    struct Var { const char *name; QStandardPaths::StandardLocation loc; };
    const Var vars[] = {
        { "APPDATA",      QStandardPaths::AppDataLocation },
        { "LOCALAPPDATA", QStandardPaths::AppLocalDataLocation },
        { "PROGRAMFILES", QStandardPaths::ApplicationsLocation },
        { "USERPROFILE",  QStandardPaths::HomeLocation },
    };
    Q_UNUSED(vars);

    // 用环境变量直接替换，简单可靠
    const QStringList names = {
        QStringLiteral("APPDATA"),
        QStringLiteral("LOCALAPPDATA"),
        QStringLiteral("PROGRAMFILES"),
        QStringLiteral("PROGRAMFILES(X86)"),
        QStringLiteral("USERPROFILE"),
        QStringLiteral("TEMP"),
    };

    for (const QString &n : names) {
        const QString value = qEnvironmentVariable(n.toUtf8().constData());
        if (value.isEmpty()) continue;
        out.replace(QLatin1Char('%') + n + QLatin1Char('%'), value, Qt::CaseInsensitive);
    }

    return out;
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
    if (info.builtin) {
        if (error) *error = QStringLiteral("内置插件没有独立进程");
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
