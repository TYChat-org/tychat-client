#include "xpr/Manifest.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSet>

#include <algorithm>

namespace xpr {

namespace {

QString trimmedString(const QJsonObject &o, const QString &key)
{
    return o.value(key).toString().trimmed();
}

/** 配置 key 规则与 RpcDispatcher::isValidKey 一致：1–128 个 ASCII 字母数字 . _ - : */
bool isValidConfigKey(const QString &key)
{
    if (key.isEmpty() || key.size() > 128) return false;
    for (const QChar &c : key) {
        const ushort u = c.unicode();
        const bool ok = (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9')
                        || u == '.' || u == '_' || u == '-' || u == ':';
        if (!ok) return false;
    }
    return true;
}

/** 解析 contributes.configuration.fields[]：无效 key、重复 key、未知类型按规则跳过/降级 */
QList<ConfigField> parseConfigFields(const QJsonObject &cfg)
{
    QList<ConfigField> out;
    QSet<QString> seen;
    for (const QJsonValue &fv : cfg.value(QStringLiteral("fields")).toArray()) {
        if (!fv.isObject()) continue;
        const QJsonObject fo = fv.toObject();
        ConfigField f;
        f.key = trimmedString(fo, QStringLiteral("key"));
        if (!isValidConfigKey(f.key) || seen.contains(f.key)) continue;
        f.type = trimmedString(fo, QStringLiteral("type")).toLower();
        if (f.type != QLatin1String("string") && f.type != QLatin1String("text")
            && f.type != QLatin1String("int") && f.type != QLatin1String("bool")
            && f.type != QLatin1String("enum")) {
            f.type = QStringLiteral("string");
        }
        f.title = trimmedString(fo, QStringLiteral("title"));
        if (f.title.isEmpty()) f.title = f.key;
        f.description = fo.value(QStringLiteral("description")).toString();
        f.secret = fo.value(QStringLiteral("secret")).toBool(false);
        for (const QJsonValue &ov : fo.value(QStringLiteral("options")).toArray()) {
            if (ov.isString()) f.options.append(ov.toString());
        }
        if (f.type == QLatin1String("enum") && f.options.isEmpty()) f.type = QStringLiteral("string");
        if (fo.contains(QStringLiteral("default"))) {
            f.hasDefault = true;
            f.defaultValue = fo.value(QStringLiteral("default"));
        }
        seen.insert(f.key);
        out.append(f);
    }
    return out;
}

/** 解析 contributes.commands[]：name 小写、[a-z][a-z0-9_-]{0,31}；非法/重名跳过 */
QList<CommandContribution> parseCommands(const QJsonArray &arr)
{
    QList<CommandContribution> out;
    QSet<QString> seen;
    for (const QJsonValue &cv : arr) {
        if (!cv.isObject()) continue;
        const QJsonObject co = cv.toObject();
        CommandContribution c;
        c.name = trimmedString(co, QStringLiteral("name")).toLower();
        bool ok = c.name.size() >= 1 && c.name.size() <= 32
                  && c.name.at(0) >= QLatin1Char('a') && c.name.at(0) <= QLatin1Char('z');
        for (int i = 1; ok && i < c.name.size(); ++i) {
            const QChar ch = c.name.at(i);
            const bool good = (ch >= QLatin1Char('a') && ch <= QLatin1Char('z'))
                              || (ch >= QLatin1Char('0') && ch <= QLatin1Char('9'))
                              || ch == QLatin1Char('_') || ch == QLatin1Char('-');
            if (!good) ok = false;
        }
        if (!ok || seen.contains(c.name)) continue;
        c.description = co.value(QStringLiteral("description")).toString().left(120);
        c.argsHint = co.value(QStringLiteral("argsHint")).toString().left(40);
        c.permission = trimmedString(co, QStringLiteral("permission"));
        seen.insert(c.name);
        out.append(c);
    }
    return out;
}

/** 解析 contributes.messageActions[]：id 同命令规则（小写）；非法/重名跳过 */
QList<MessageActionContribution> parseMessageActions(const QJsonArray &arr)
{
    QList<MessageActionContribution> out;
    QSet<QString> seen;
    for (const QJsonValue &av : arr) {
        if (!av.isObject()) continue;
        const QJsonObject ao = av.toObject();
        MessageActionContribution a;
        a.id = trimmedString(ao, QStringLiteral("id")).toLower();
        bool ok = a.id.size() >= 1 && a.id.size() <= 32
                  && a.id.at(0) >= QLatin1Char('a') && a.id.at(0) <= QLatin1Char('z');
        for (int i = 1; ok && i < a.id.size(); ++i) {
            const QChar ch = a.id.at(i);
            const bool good = (ch >= QLatin1Char('a') && ch <= QLatin1Char('z'))
                              || (ch >= QLatin1Char('0') && ch <= QLatin1Char('9'))
                              || ch == QLatin1Char('_') || ch == QLatin1Char('-');
            if (!good) ok = false;
        }
        if (!ok || seen.contains(a.id)) continue;
        a.title = ao.value(QStringLiteral("title")).toString().trimmed().left(60);
        if (a.title.isEmpty()) a.title = a.id;
        a.permission = trimmedString(ao, QStringLiteral("permission"));
        seen.insert(a.id);
        out.append(a);
    }
    return out;
}

/** 解析 v2 的 contributes.themes[]：id 同命令规则；colors 只认 19 个主题字段且必须是 #rrggbb；空 colors/非法跳过；每插件最多 8 个 */
QList<ThemeContribution> parseThemes(const QJsonArray &arr)
{
    QList<ThemeContribution> out;
    QSet<QString> seen;
    static const QSet<QString> fields = {
        QStringLiteral("windowBg"), QStringLiteral("panelBg"), QStringLiteral("inputBg"),
        QStringLiteral("text"), QStringLiteral("textDim"), QStringLiteral("border"),
        QStringLiteral("accent"), QStringLiteral("selectionBg"), QStringLiteral("selectionText"),
        QStringLiteral("buttonBg"), QStringLiteral("buttonHover"),
        QStringLiteral("bubbleMine"), QStringLiteral("bubbleMineText"),
        QStringLiteral("bubbleOther"), QStringLiteral("bubbleOtherText"),
        QStringLiteral("danger"), QStringLiteral("online"), QStringLiteral("offline"),
        QStringLiteral("avatarText"),
    };
    const auto isHex = [](const QString &s) {
        if (s.size() != 7 || s.at(0) != QLatin1Char('#')) return false;
        for (int i = 1; i < 7; ++i) {
            const QChar ch = s.at(i);
            const bool ok = (ch >= QLatin1Char('0') && ch <= QLatin1Char('9'))
                            || (ch >= QLatin1Char('a') && ch <= QLatin1Char('f'))
                            || (ch >= QLatin1Char('A') && ch <= QLatin1Char('F'));
            if (!ok) return false;
        }
        return true;
    };
    for (const QJsonValue &tv : arr) {
        if (out.size() >= 8) break;
        if (!tv.isObject()) continue;
        const QJsonObject to = tv.toObject();
        ThemeContribution t;
        t.id = trimmedString(to, QStringLiteral("id")).toLower();
        bool ok = t.id.size() >= 1 && t.id.size() <= 32
                  && t.id.at(0) >= QLatin1Char('a') && t.id.at(0) <= QLatin1Char('z');
        for (int i = 1; ok && i < t.id.size(); ++i) {
            const QChar ch = t.id.at(i);
            const bool good = (ch >= QLatin1Char('a') && ch <= QLatin1Char('z'))
                              || (ch >= QLatin1Char('0') && ch <= QLatin1Char('9'))
                              || ch == QLatin1Char('_') || ch == QLatin1Char('-');
            if (!good) ok = false;
        }
        if (!ok || seen.contains(t.id)) continue;
        t.name = to.value(QStringLiteral("name")).toString().trimmed().left(40);
        if (t.name.isEmpty()) t.name = t.id;
        const QString base = trimmedString(to, QStringLiteral("base")).toLower();
        t.base = (base == QLatin1String("light")) ? QStringLiteral("light") : QStringLiteral("dark");
        const QJsonObject colors = to.value(QStringLiteral("colors")).toObject();
        for (auto it = colors.constBegin(); it != colors.constEnd(); ++it) {
            if (!fields.contains(it.key())) continue;
            const QString v = it.value().toString().trimmed();
            if (isHex(v)) t.colors.insert(it.key(), v.toLower());
        }
        if (t.colors.isEmpty()) continue;
        seen.insert(t.id);
        out.append(t);
    }
    return out;
}

/** 解析 v2 的 contributes.menus[]，也接受 v1 的 ui.menu[] 同构数组。 */
void parseMenus(const QJsonArray &arr, const QString &pluginId, QList<MenuContribution> *out)
{
    for (const QJsonValue &v : arr) {
        if (!v.isObject()) continue;
        const QJsonObject mo = v.toObject();

        MenuContribution item;
        item.id = trimmedString(mo, QStringLiteral("id"));
        item.slot = trimmedString(mo, QStringLiteral("slot"));
        item.label = trimmedString(mo, QStringLiteral("label"));
        item.action = trimmedString(mo, QStringLiteral("action"));
        item.target = mo.value(QStringLiteral("target")).toString();

        if (item.slot.isEmpty()) item.slot = QStringLiteral("MenuServices");
        if (item.action.isEmpty()) item.action = QStringLiteral("launch");
        if (item.label.isEmpty()) continue;
        if (item.label.size() > 64) item.label = item.label.left(64);
        if (item.id.isEmpty()) {
            item.id = QStringLiteral("%1.menu.%2").arg(pluginId).arg(out->size());
        }

        out->append(item);
    }
}

/** 解析 v2 的 contributes.panels[]，也接受 v1 的单个 ui.panel 对象。 */
void parsePanel(const QJsonObject &po, const QString &pluginId, QList<PanelContribution> *out)
{
    PanelContribution panel;
    panel.id = trimmedString(po, QStringLiteral("id"));
    panel.slot = trimmedString(po, QStringLiteral("slot"));
    panel.title = trimmedString(po, QStringLiteral("title"));
    panel.file = trimmedString(po, QStringLiteral("file"));

    // v1 用 panel.type 表达渲染方式；v2 用 renderer。builtin 管理器在两版里是同一个东西。
    QString renderer = trimmedString(po, QStringLiteral("renderer"));
    const QString legacyType = trimmedString(po, QStringLiteral("type"));
    if (renderer.isEmpty()) renderer = legacyType;
    if (renderer == QLatin1String("plugin-manager")) renderer = QStringLiteral("builtin.manager");
    if (renderer.isEmpty()) renderer = QStringLiteral("html");

    panel.renderer = renderer;
    if (panel.slot.isEmpty()) panel.slot = QStringLiteral("TabsRight");
    if (panel.id.isEmpty()) panel.id = QStringLiteral("%1.panel").arg(pluginId);

    // title 为空时由校验器回填为插件名
    out->append(panel);
}

} // namespace

Manifest parseManifestJson(const QJsonObject &o, const QString &pluginDir)
{
    Manifest m;
    m.dir = pluginDir;

    // ---- 身份 ----
    if (o.contains(QStringLiteral("apiVersion")) && o.value(QStringLiteral("apiVersion")).isDouble()) {
        m.apiVersion = o.value(QStringLiteral("apiVersion")).toInt();
    } else {
        // 缺 apiVersion = 按 v1 处理并打上 legacy 标记（只登记，不授予运行期 API）
        m.apiVersion = kApiVersion;
        m.legacy = true;
    }

    m.id = trimmedString(o, QStringLiteral("id"));
    m.name = trimmedString(o, QStringLiteral("name"));
    m.version = trimmedString(o, QStringLiteral("version"));
    m.description = o.value(QStringLiteral("description")).toString();
    m.author = o.value(QStringLiteral("author")).toString();

    // ---- v1 遗留字段：type / entry ----
    m.legacyType = trimmedString(o, QStringLiteral("type"));
    m.entry = trimmedString(o, QStringLiteral("entry"));

    // ---- 运行时 ----
    const QJsonValue runtimeVal = o.value(QStringLiteral("runtime"));
    if (runtimeVal.isObject()) {
        const QJsonObject ro = runtimeVal.toObject();
        m.hasRuntime = true;
        const QString rt = trimmedString(ro, QStringLiteral("type"));
        if (rt == QLatin1String("in-process") || rt == QLatin1String("builtin")) {
            m.runtimeType = RuntimeType::InProcess;
        } else if (rt == QLatin1String("process") || rt.isEmpty()) {
            m.runtimeType = RuntimeType::Process;
        }
        const QString entry = trimmedString(ro, QStringLiteral("entry"));
        if (!entry.isEmpty()) m.entry = entry;

        const QJsonArray args = ro.value(QStringLiteral("args")).toArray();
        for (const QJsonValue &a : args) {
            if (a.isString()) m.args.append(a.toString());
        }

        if (ro.value(QStringLiteral("readyTimeoutMs")).isDouble()) {
            m.readyTimeoutMs = ro.value(QStringLiteral("readyTimeoutMs")).toInt();
        }

        // stdio 默认 inherit：不桥接就不会把交互式插件（如 Hub 启动器）挂死
        const QString stdioMode = trimmedString(ro, QStringLiteral("stdio"));
        m.stdio = (stdioMode == QLatin1String("rpc")) ? StdioMode::Rpc : StdioMode::Inherit;

        const QJsonObject restart = ro.value(QStringLiteral("restart")).toObject();
        if (restart.value(QStringLiteral("maxAttempts")).isDouble()) {
            m.restartMaxAttempts = restart.value(QStringLiteral("maxAttempts")).toInt();
        }
        if (restart.value(QStringLiteral("windowMs")).isDouble()) {
            m.restartWindowMs = restart.value(QStringLiteral("windowMs")).toInt();
        }
    } else if (m.legacyType == QLatin1String("builtin")) {
        // 旧 builtin 类型没有独立进程
        m.runtimeType = RuntimeType::InProcess;
    }

    // ---- 依赖 ----
    const QJsonValue reqVal = o.value(QStringLiteral("requires"));
    if (reqVal.isObject()) {
        const QJsonObject ro = reqVal.toObject();
        if (ro.value(QStringLiteral("hostApi")).isDouble()) {
            m.hostApi = ro.value(QStringLiteral("hostApi")).toInt();
        }
        for (const QJsonValue &p : ro.value(QStringLiteral("plugins")).toArray()) {
            if (p.isString()) m.requiresPlugins.append(p.toString());
        }
    }

    // ---- 声明 ----
    for (const QJsonValue &c : o.value(QStringLiteral("capabilities")).toArray()) {
        if (c.isString()) {
            m.capabilities.append(c.toString());
            m.declaredCapabilities.append(c.toString());
        }
    }
    for (const QJsonValue &p : o.value(QStringLiteral("permissions")).toArray()) {
        if (p.isString()) m.permissions.append(p.toString());
    }
    for (const QJsonValue &s : o.value(QStringLiteral("subscriptions")).toArray()) {
        if (s.isString()) m.subscriptions.append(s.toString());
    }

    const QJsonValue contributesVal = o.value(QStringLiteral("contributes"));
    const QJsonObject contributes = contributesVal.toObject();
    if (!contributes.isEmpty()) {
        for (const QJsonValue &c : contributes.value(QStringLiteral("capabilities")).toArray()) {
            if (c.isString()) {
                m.capabilities.append(c.toString());
                m.declaredCapabilities.append(c.toString());
            }
        }
        parseMenus(contributes.value(QStringLiteral("menus")).toArray(), m.id, &m.menus);
        m.configFields = parseConfigFields(contributes.value(QStringLiteral("configuration")).toObject());
        m.commands = parseCommands(contributes.value(QStringLiteral("commands")).toArray());
        m.messageActions = parseMessageActions(contributes.value(QStringLiteral("messageActions")).toArray());
        m.themes = parseThemes(contributes.value(QStringLiteral("themes")).toArray());

        for (const QJsonValue &pv : contributes.value(QStringLiteral("panels")).toArray()) {
            if (pv.isObject()) parsePanel(pv.toObject(), m.id, &m.panels);
        }

        for (const QJsonValue &piv : contributes.value(QStringLiteral("pipelines")).toArray()) {
            if (!piv.isObject()) continue;
            const QJsonObject pio = piv.toObject();
            PipelineContribution pc;
            pc.stage = trimmedString(pio, QStringLiteral("stage"));
            if (pio.value(QStringLiteral("priority")).isDouble()) {
                pc.priority = pio.value(QStringLiteral("priority")).toInt();
            }
            if (!pc.stage.isEmpty()) m.pipelines.append(pc);
        }
    }

    // ---- v1 遗留 UI 声明（只在 v2 未声明对应贡献时启用）----
    const QJsonValue uiVal = o.value(QStringLiteral("ui"));
    if (uiVal.isObject()) {
        const QJsonObject ui = uiVal.toObject();

        if (m.menus.isEmpty()) {
            parseMenus(ui.value(QStringLiteral("menu")).toArray(), m.id, &m.menus);
        }

        // 独立顶级菜单：声明后本插件的菜单项不再挂到「服务」菜单
        m.menuTitle = trimmedString(ui, QStringLiteral("menuTitle"));
        if (m.menuTitle.size() > 32) m.menuTitle = m.menuTitle.left(32);

        // 运行状态文件：主程序「运行状态」动作读取并展示
        m.statusFile = trimmedString(ui, QStringLiteral("statusFile"));

        if (m.panels.isEmpty()) {
            const QJsonValue panelVal = ui.value(QStringLiteral("panel"));
            if (panelVal.isObject()) parsePanel(panelVal.toObject(), m.id, &m.panels);
        }
    }

    return m;
}

Manifest loadManifestFile(const QString &pluginDir, const QString &jsonPath, QString *error)
{
    Manifest invalid;
    invalid.dir = pluginDir;

    QFile f(jsonPath);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("无法读取 plugin.json");
        return invalid;
    }

    if (f.size() > kMaxManifestBytes) {
        f.close();
        if (error) *error = QStringLiteral("plugin.json 超过 %1 字节").arg(kMaxManifestBytes);
        return invalid;
    }

    const QByteArray raw = f.readAll();
    f.close();

    QJsonParseError parseErr{};
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &parseErr);
    if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
        if (error) *error = QStringLiteral("plugin.json 不是合法 JSON 对象");
        return invalid;
    }

    Manifest m = parseManifestJson(doc.object(), pluginDir);
    m.manifestHash = QString::fromLatin1(
        QCryptographicHash::hash(raw, QCryptographicHash::Sha256).toHex());
    // 注意：此处只做解析，不设 valid——校验在 ManifestValidator 里
    if (error) error->clear();
    return m;
}

QString pluginContentFingerprint(const QString &pluginDir)
{
    QStringList files;
    QDirIterator it(pluginDir, QDir::Files | QDir::Hidden | QDir::NoSymLinks,
                    QDirIterator::Subdirectories);
    const QDir root(pluginDir);
    while (it.hasNext()) {
        it.next();
        const QString rel = root.relativeFilePath(it.filePath());
        bool skip = false;
        const QStringList segs = rel.split(QLatin1Char('/'));
        for (const QString &s : segs) {
            if (s.startsWith(QLatin1Char('.'))) { skip = true; break; }
        }
        if (!skip && segs.value(0) == QLatin1String("settings")) skip = true;
        if (!skip) files.append(rel);
    }
    std::sort(files.begin(), files.end());

    QCryptographicHash h(QCryptographicHash::Sha256);
    for (const QString &rel : files) {
        h.addData(rel.toUtf8());
        h.addData("\0", 1);
        QFile f(root.absoluteFilePath(rel));
        if (f.open(QIODevice::ReadOnly)) {
            char buf[65536];
            qint64 n = 0;
            while ((n = f.read(buf, sizeof(buf))) > 0) h.addData(buf, int(n));
        } else {
            h.addData("<unreadable>", 12);
        }
        h.addData("\0", 1);
    }
    return QString::fromLatin1(h.result().toHex());
}

} // namespace xpr
