#include "core/PluginManager.h"

#include "xpr/Kernel.h"
#include "xpr/Manifest.h"

namespace tychat {

namespace {

/**
 * 把 v2 清单投影成 v1 的视图结构。
 *
 * 只做字段搬运与命名还原，不做任何业务判断——所有校验与映射都已在
 * xpr::ManifestValidator 里完成。
 */
PluginInfo projectToLegacy(const xpr::Manifest &m)
{
    PluginInfo info;
    info.id = m.id;
    info.name = m.name;
    info.version = m.version;
    info.type = m.legacyType;
    info.description = m.description;
    info.author = m.author;
    info.dir = m.dir;
    info.valid = m.valid;
    info.builtin = (m.runtimeType == xpr::RuntimeType::InProcess);
    info.entry = m.isProcess() ? m.entry : QString();
    info.permissions = m.permissions;
    info.configFields = m.configFields;
    info.themes = m.themes;
    info.menuTitle = m.menuTitle;
    info.statusFile = m.statusFile.isEmpty() ? QString() : xpr::Kernel::expandPath(m.statusFile);

    for (const xpr::MenuContribution &c : m.menus) {
        PluginMenuItem item;
        item.label = c.label;
        item.action = c.action;
        item.target = c.target;
        item.slot = c.slot;
        info.menuItems.append(item);
    }

    if (!m.panels.isEmpty()) {
        const xpr::PanelContribution &p = m.panels.first();
        info.panel.id = p.id;
        info.panel.title = p.title;
        info.panel.file = p.file;
        info.panel.absPath = p.absPath;
        info.panel.valid = p.valid;
        // M3：直接暴露渲染器名，由 PanelRendererRegistry 查表；内核不再认识具体类型
        info.panel.type = p.renderer;
    }

    return info;
}

} // namespace

PluginManager::PluginManager(QObject *parent)
    : QObject(parent)
    , m_kernel(new xpr::Kernel(this))
{
    // TYCHAT_XPR=0：插件系统总开关（禁用全部插件，主程序按「无插件」运行）
    m_disabled = (qEnvironmentVariable("TYCHAT_XPR") == QLatin1String("0"));
    // 内核的状态与日志事件原样转发给上层（面板、状态栏）
    connect(m_kernel, &xpr::Kernel::pluginStateChanged, this,
            [this](const QString &id, xpr::PluginState state, const QString &detail) {
                emit pluginStateChanged(id, state, detail);
            });
    connect(m_kernel, &xpr::Kernel::pluginLogAppended, this,
            [this](const QString &id, const QString &line, bool isError) {
                emit pluginLogAppended(id, line, isError);
            });
    connect(m_kernel, &xpr::Kernel::panelUpdated, this,
            [this](const QString &pluginId, const QJsonObject &payload) {
                emit pluginPanelUpdated(pluginId, payload);
            });

    // 异步扫描：内核对账完成后再投影视图，避免上层读到半成品
    connect(m_kernel, &xpr::Kernel::scanStarted, this, [this] {
        emit scanStarted();
    });
    connect(m_kernel, &xpr::Kernel::scanFinished, this, [this](int validCount) {
        syncView();
        emit scanFinished(validCount);
    });
}

void PluginManager::syncView()
{
    m_view.clear();
    for (const xpr::Manifest &m : m_kernel->manifests()) {
        m_view.append(projectToLegacy(m));
    }
}

int PluginManager::scan(const QString &appDir)
{
    if (m_disabled) return 0;
    const int valid = m_kernel->scan(appDir);
    syncView();
    emit scanned(valid);
    return valid;
}

void PluginManager::scanAsync(const QString &appDir)
{
    if (m_disabled) return;
    m_kernel->scanAsync(appDir);
}

bool PluginManager::isScanning() const
{
    return m_kernel->isScanning();
}

int PluginManager::count() const
{
    return int(m_view.size());
}

bool PluginManager::hasType(const QString &type) const
{
    return !m_kernel->withLegacyType(type).isEmpty();
}

PluginInfo PluginManager::findFirst(const QString &type) const
{
    const QList<xpr::Manifest> list = m_kernel->withLegacyType(type);
    if (list.isEmpty()) return PluginInfo();
    return projectToLegacy(list.first());
}

PluginInfo PluginManager::findById(const QString &id) const
{
    for (const PluginInfo &p : m_view) {
        if (p.id == id) return p;
    }
    return PluginInfo();
}

bool PluginManager::pluginDirExists(const QString &appDir)
{
    return xpr::Kernel::pluginDirExists(appDir);
}

QString PluginManager::pluginDirOf(const QString &appDir)
{
    return xpr::Kernel::pluginDirOf(appDir);
}

bool PluginManager::launch(const PluginInfo &info, QString *error)
{
    // 语义：已提交启动请求，不代表 Ready
    return m_kernel->startByDir(info.dir, error);
}

void PluginManager::stop(const QString &id)
{
    m_kernel->stop(id);
}

bool PluginManager::restart(const QString &id, QString *error)
{
    return m_kernel->restart(id, error);
}

bool PluginManager::isRunning(const QString &id) const
{
    return m_kernel->isRunning(id);
}

xpr::PluginState PluginManager::stateOf(const QString &id) const
{
    return m_kernel->stateOf(id);
}

qint64 PluginManager::pidOf(const QString &id) const
{
    return m_kernel->pidOf(id);
}

QStringList PluginManager::logOf(const QString &id) const
{
    return m_kernel->logLines(id);
}

QJsonArray PluginManager::auditJson() const
{
    return m_kernel->auditLog().toJson();
}

void PluginManager::setAuditFilePath(const QString &path)
{
    m_kernel->setAuditFilePath(path);
}

QJsonObject PluginManager::resourceReport() const
{
    return m_kernel->resourceReport();
}

QString PluginManager::expandPath(const QString &path)
{
    return xpr::Kernel::expandPath(path);
}

void PluginManager::setHostCallbacks(const xpr::HostCallbacks &callbacks)
{
    m_kernel->setHostCallbacks(callbacks);
}

void PluginManager::publish(const QString &topic, const QJsonObject &payload)
{
    m_kernel->publish(topic, payload);
}

void PluginManager::publishSticky(const QString &topic, const QJsonObject &payload)
{
    m_kernel->publishSticky(topic, payload);
}

QJsonObject PluginManager::panelData(const QString &pluginId, const QString &panelId) const
{
    return m_kernel->panelData(pluginId, panelId);
}

bool PluginManager::invokeUiAction(const QString &pluginId, const QString &slot,
                                   const QString &actionId, const QJsonObject &context,
                                   std::function<void(bool, const QJsonObject &)> done)
{
    return m_kernel->invokeUiAction(pluginId, slot, actionId, context, std::move(done));
}

bool PluginManager::pullPanel(const QString &pluginId, const QString &panelId,
                              std::function<void(bool, const QJsonObject &)> done)
{
    return m_kernel->pullPanel(pluginId, panelId, std::move(done));
}

QList<xpr::CommandInfo> PluginManager::commands() const
{
    return m_kernel->commands();
}

bool PluginManager::invokeCommand(const QString &pluginId, const QString &command,
                                  const QString &args, const QString &conversationId,
                                  std::function<void(bool, const QJsonObject &)> done)
{
    return m_kernel->invokeCommand(pluginId, command, args, conversationId, std::move(done));
}

void PluginManager::setDevDirs(const QStringList &dirs)
{
    if (m_disabled) return;

    m_kernel->setDevDirs(dirs);
}

void PluginManager::setTraceEnabled(bool enabled)
{
    m_kernel->setTraceEnabled(enabled);
}

void PluginManager::runPipeline(xpr::Pipeline::Stage stage, const QJsonObject &message,
                                int budgetMs, std::function<void(const QJsonObject &)> done)
{
    m_kernel->runPipeline(stage, message, budgetMs,
                          [done](const xpr::Pipeline::Result &result) {
                              QJsonObject out;
                              switch (result.action) {
                              case xpr::Pipeline::Action::Drop:
                                  out.insert(QStringLiteral("action"), QStringLiteral("drop"));
                                  break;
                              case xpr::Pipeline::Action::Replace:
                                  out.insert(QStringLiteral("action"), QStringLiteral("replace"));
                                  break;
                              default:
                                  out.insert(QStringLiteral("action"), QStringLiteral("pass"));
                                  break;
                              }
                              out.insert(QStringLiteral("message"), result.message);
                              out.insert(QStringLiteral("decidedBy"), result.decidedBy);
                              out.insert(QStringLiteral("timedOut"), result.timedOut);
                              out.insert(QStringLiteral("busy"), result.busy);
                              if (done) done(out);
                          });
}

bool PluginManager::pipelineBusy() const
{
    return m_kernel->pipelineBusy();
}

QList<QPair<PluginInfo, PluginMenuItem>> PluginManager::slotItems(const QString &slot) const
{
    QList<QPair<PluginInfo, PluginMenuItem>> out;
    for (const PluginInfo &p : m_view) {
        for (const PluginMenuItem &it : p.menuItems) {
            const QString s = it.slot.isEmpty() ? QStringLiteral("MenuServices") : it.slot;
            if (s == slot) out.append(qMakePair(p, it));
        }
    }
    return out;
}

QList<xpr::MessageActionInfo> PluginManager::messageActions() const
{
    return m_kernel->messageActions();
}

bool PluginManager::invokeMessageAction(const QString &pluginId, const QString &action, const QJsonObject &message,
                                        std::function<void(bool, const QJsonObject &)> done)
{
    return m_kernel->invokeMessageAction(pluginId, action, message, done);
}

bool PluginManager::invokeCardAction(const QString &pluginId, const QString &action, const QString &messageId,
                                     const QString &conversationId, const QJsonObject &values,
                                     std::function<void(bool, const QJsonObject &)> done)
{
    return m_kernel->invokeCardAction(pluginId, action, messageId, conversationId, values, done);
}

xpr::TrustInfo PluginManager::trustInfo(const QString &id) const
{
    return m_kernel->trustInfo(id);
}

void PluginManager::trust(const QString &id)
{
    m_kernel->trust(id);
}

void PluginManager::trustWithGrants(const QString &id, const QStringList &grants)
{
    m_kernel->trustWithGrants(id, grants);
}

void PluginManager::revokeTrust(const QString &id)
{
    m_kernel->revokeTrust(id);
}

} // namespace tychat
