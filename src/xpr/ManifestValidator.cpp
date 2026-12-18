#include "xpr/ManifestValidator.h"

#include <QDir>
#include <QFileInfo>

namespace xpr {

namespace {

/** 不需要外部文件的面板渲染器：由内核或插件 RPC 直接填充内容。 */
bool rendererNeedsFile(const QString &renderer)
{
    return !(renderer == QLatin1String("builtin.manager")
             || renderer == QLatin1String("kv")
             || renderer == QLatin1String("log"));
}

void addCapability(QStringList *caps, const QString &cap)
{
    if (cap.isEmpty()) return;
    if (!caps->contains(cap)) caps->append(cap);
}

/** 校验失败：写入原因并返回 */
Manifest reject(Manifest m, const QString &reason)
{
    m.valid = false;
    m.state = PluginState::Rejected;
    m.error = reason;
    return m;
}

/**
 * 把相对路径解析到插件目录内，并确认解析结果没有跑出目录。
 * 返回空字符串表示越界或不存在。
 *
 * 注意：必须按「目录 + 分隔符」比较，不能用裸前缀——
 * 否则 ExPlugin/hub2/evil.exe 会被误判成在 ExPlugin/hub/ 内。
 */
QString resolveInside(const QString &pluginDir, const QString &relative)
{
    if (relative.isEmpty()) return QString();

    const QString rawDir = QFileInfo(pluginDir).canonicalFilePath();
    if (rawDir.isEmpty()) return QString();
    const QString canonicalDir = QDir::cleanPath(rawDir);

    const QString abs = QDir(pluginDir).absoluteFilePath(relative);
    const QString rawAbs = QFileInfo(abs).canonicalFilePath();
    if (rawAbs.isEmpty()) return QString();
    const QString canonicalAbs = QDir::cleanPath(rawAbs);

    // 目录本身不算文件
    if (canonicalAbs.compare(canonicalDir, Qt::CaseInsensitive) == 0) return QString();

    const QString prefix = canonicalDir + QLatin1Char('/');
    if (!canonicalAbs.startsWith(prefix, Qt::CaseInsensitive)) return QString();
    return canonicalAbs;
}

} // namespace

bool isValidPluginId(const QString &id)
{
    if (id.isEmpty() || id.size() > 64) return false;
    for (const QChar &c : id) {
        if (!c.isLetterOrNumber() && c != QLatin1Char('-') && c != QLatin1Char('_')) return false;
    }
    return true;
}

Manifest validateManifest(Manifest m)
{
    m.error.clear();

    // ---- 1. 身份 ----
    if (!isValidPluginId(m.id)) return reject(m, QStringLiteral("插件 id 非法或缺失"));
    if (m.name.isEmpty()) return reject(m, QStringLiteral("缺少 name"));

    // ---- 2. 契约版本 ----
    if (m.apiVersion <= 0) return reject(m, QStringLiteral("apiVersion 必须是正整数"));
    if (m.apiVersion > kApiVersion) {
        return reject(m, QStringLiteral("插件要求 apiVersion %1，当前内核只支持 %2，请升级客户端")
                             .arg(m.apiVersion).arg(kApiVersion));
    }
    if (m.hostApi > kApiVersion) {
        return reject(m, QStringLiteral("插件要求 hostApi %1，当前内核只支持 %2")
                             .arg(m.hostApi).arg(kApiVersion));
    }

    // ---- 3. 运行形态：v2 的 runtime 优先，缺失时回落到 v1 的 type ----
    if (!m.hasRuntime) {
        if (m.legacyType.isEmpty()) {
            return reject(m, QStringLiteral("缺少 runtime 或 type"));
        }
        m.runtimeType = (m.legacyType == QLatin1String("builtin"))
                            ? RuntimeType::InProcess
                            : RuntimeType::Process;
    }

    // ---- 4. 进程型插件：entry 必须在插件目录内且真实存在 ----
    if (m.isProcess()) {
        if (m.entry.isEmpty()) return reject(m, QStringLiteral("进程型插件缺少 entry"));

        const QString entryAbs = resolveInside(m.dir, m.entry);
        if (entryAbs.isEmpty()) return reject(m, QStringLiteral("entry 越出插件目录或不存在"));
        if (!QFileInfo(entryAbs).isFile()) return reject(m, QStringLiteral("entry 不是文件"));
    }

    // ---- 5. 能力：注入 v1 类型的等价能力，保证门面查询语义不变 ----
    if (m.runtimeType == RuntimeType::InProcess) {
        addCapability(&m.capabilities, QStringLiteral("builtin"));
    } else if (m.legacyType == QLatin1String("server")) {
        addCapability(&m.capabilities, QStringLiteral("ServiceServer"));
    } else if (m.legacyType == QLatin1String("tool")) {
        addCapability(&m.capabilities, QStringLiteral("tool"));
    }

    // ---- 6. 派生 legacyType（供 PluginManager 门面投影）----
    if (m.legacyType.isEmpty()) {
        if (m.runtimeType == RuntimeType::InProcess) {
            m.legacyType = QStringLiteral("builtin");
        } else if (m.capabilities.contains(QStringLiteral("ServiceServer"))) {
            m.legacyType = QStringLiteral("server");
        } else if (m.capabilities.contains(QStringLiteral("tool"))) {
            m.legacyType = QStringLiteral("tool");
        }
    }

    // ---- 7. 面板：文件必须落在插件目录内；文件缺失只让面板失效，不影响插件 ----
    for (PanelContribution &panel : m.panels) {
        panel.valid = false;
        if (panel.title.isEmpty()) panel.title = m.name;

        if (!rendererNeedsFile(panel.renderer)) {
            panel.valid = true;
            continue;
        }

        if (panel.renderer == QLatin1String("html")) {
            const QString abs = resolveInside(m.dir, panel.file);
            if (abs.isEmpty()) continue;
            if (!QFileInfo(abs).isFile()) continue;
            panel.absPath = abs;
            panel.valid = true;
        }
        // 未识别的渲染器：面板失效，插件仍可用（M3 会给出明确诊断）
    }

    m.valid = true;
    m.state = PluginState::Validated;
    return m;
}

Manifest validatePluginDir(const QString &pluginDir, QString *error)
{
    const QString manifestPath = QDir(pluginDir).absoluteFilePath(QStringLiteral("plugin.json"));

    QString parseError;
    Manifest m = loadManifestFile(pluginDir, manifestPath, &parseError);
    if (!parseError.isEmpty()) {
        m = reject(m, parseError);
    } else {
        m = validateManifest(m);
    }

    // 目录内容指纹（含代码/脚本）在解析校验通过后统一计算；
    // 只改 plugin.json 文本之外的代码也会使信任失效并要求重新确认。
    if (m.valid) m.manifestHash = pluginContentFingerprint(pluginDir);

    if (error) *error = m.valid ? QString() : m.error;
    return m;
}

} // namespace xpr
