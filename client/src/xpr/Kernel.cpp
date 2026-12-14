#include "xpr/Kernel.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QSet>
#include <QStringList>

#include <functional>

#include "plugin-api.h"
#include "xpr/ManifestValidator.h"
#include "xpr/PluginLog.h"
#include "xpr/ProcessHost.h"

namespace xpr {

Kernel::Kernel(QObject *parent)
    : QObject(parent)
    , m_log(new PluginLog(2000, this))
{
    connect(m_log, &PluginLog::lineAppended, this,
            [this](const QString &id, const QString &line, bool isError) {
                emit pluginLogAppended(id, line, isError);
            });
}

Kernel::~Kernel()
{
    stopAll();
}

QString Kernel::pluginDirOf(const QString &appDir)
{
    return QDir(appDir).absoluteFilePath(QStringLiteral("ExPlugin"));
}

bool Kernel::pluginDirExists(const QString &appDir)
{
    return QFileInfo(pluginDirOf(appDir)).isDir();
}

// ---------------------------------------------------------------------------
// 扫描与对账
// ---------------------------------------------------------------------------

int Kernel::scan(const QString &appDir)
{
    // 增量对账（reconcile）：不能简单清空重建。
    // PluginManagerPanel 每次刷新都会调用 scan()，清空会把运行中的实例变成孤儿。
    QHash<QString, Manifest> previous;
    for (const Manifest &m : m_manifests) previous.insert(m.id, m);

    m_manifests.clear();
    m_rejections.clear();
    m_removedIds.clear();

    const QString base = pluginDirOf(appDir);
    QDir dir(base);
    if (dir.exists()) {
        const QFileInfoList subs = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QFileInfo &sub : subs) {
            const QString folderName = sub.fileName();

            // 跳过隐藏目录（含 .backups）与被禁用的插件（目录名加 _disabled_ 前缀）
            if (folderName.startsWith(QLatin1Char('.'))) continue;
            if (folderName.startsWith(QStringLiteral("_disabled_"), Qt::CaseInsensitive)) continue;

            const QString manifest = QDir(sub.absoluteFilePath()).absoluteFilePath(QStringLiteral("plugin.json"));
            if (!QFileInfo::exists(manifest)) continue;

            QString reason;
            Manifest m = validatePluginDir(sub.absoluteFilePath(), &reason);

            if (!m.valid) {
                const Rejection r{ sub.absoluteFilePath(), m.error.isEmpty() ? reason : m.error };
                m_rejections.append(r);
                emit manifestRejected(r.dir, r.reason);
                continue;
            }

            if (findByIdPtr(m.id) != nullptr) {
                const Rejection r{ sub.absoluteFilePath(),
                                   QStringLiteral("插件 id 重复：%1").arg(m.id) };
                m_rejections.append(r);
                emit manifestRejected(r.dir, r.reason);
                continue;
            }

            // 同一 id：清单没变就保留实例状态；变了标记 NeedsRestart
            const auto it = previous.constFind(m.id);
            if (it != previous.constEnd()) {
                if (it->manifestHash == m.manifestHash) {
                    m.state = it->state;
                } else {
                    m.state = PluginState::NeedsRestart;
                }
            } else {
                m.state = PluginState::Armed;
            }

            m_manifests.append(m);
        }
    }

    // 目录消失的插件：记录 id，并停止仍在运行的进程
    for (auto it = previous.constBegin(); it != previous.constEnd(); ++it) {
        if (findByIdPtr(it.key()) != nullptr) continue;
        m_removedIds.append(it.key());

        if (ProcessHost *host = m_hosts.take(it.key())) {
            m_log->append(it.key(), QStringLiteral("[内核] 插件目录已移除，停止进程"));
            host->killNow();
            host->deleteLater();
        }
    }

    // 把运行中实例的真实状态写回清单（NeedsRestart 是待办提醒，不被覆盖）
    for (Manifest &m : m_manifests) {
        if (m.state == PluginState::NeedsRestart) continue;
        if (ProcessHost *host = m_hosts.value(m.id)) m.state = host->state();
    }

    rejectDependencyCycles();

    const int valid = int(m_manifests.size());
    emit scanned(valid);
    return valid;
}

void Kernel::rejectDependencyCycles()
{
    if (m_manifests.isEmpty()) return;

    QHash<QString, int> color; // 0 未访问 / 1 访问中 / 2 完成
    QSet<QString> cycleIds;
    QStringList stack;

    std::function<void(const QString &)> visit = [&](const QString &id) {
        color[id] = 1;
        stack.append(id);

        if (const Manifest *m = findByIdPtr(id)) {
            for (const QString &dep : m->requiresPlugins) {
                if (findByIdPtr(dep) == nullptr) continue; // 依赖未安装：不算环
                const int c = color.value(dep, 0);
                if (c == 1) {
                    const int idx = stack.indexOf(dep);
                    if (idx >= 0) {
                        for (int i = idx; i < stack.size(); ++i) cycleIds.insert(stack.at(i));
                    }
                } else if (c == 0) {
                    visit(dep);
                }
            }
        }

        stack.removeLast();
        color[id] = 2;
    };

    for (const Manifest &m : m_manifests) {
        if (color.value(m.id, 0) == 0) visit(m.id);
    }
    if (cycleIds.isEmpty()) return;

    const QStringList cycleList(cycleIds.constBegin(), cycleIds.constEnd());
    const QString chain = cycleList.join(QStringLiteral(" → "));

    QList<Manifest> kept;
    for (const Manifest &m : m_manifests) {
        if (cycleIds.contains(m.id)) {
            const Rejection r{ m.dir, QStringLiteral("循环依赖：%1").arg(chain) };
            m_rejections.append(r);
            emit manifestRejected(r.dir, r.reason);
        } else {
            kept.append(m);
        }
    }
    m_manifests = kept;
}

// ---------------------------------------------------------------------------
// 查询
// ---------------------------------------------------------------------------

const Manifest *Kernel::findByIdPtr(const QString &id) const
{
    for (const Manifest &m : m_manifests) {
        if (m.id == id) return &m;
    }
    return nullptr;
}

Manifest Kernel::findById(const QString &id) const
{
    const Manifest *m = findByIdPtr(id);
    return m ? *m : Manifest();
}

bool Kernel::hasCapability(const QString &capability) const
{
    for (const Manifest &m : m_manifests) {
        if (m.capabilities.contains(capability)) return true;
    }
    return false;
}

QList<Manifest> Kernel::withLegacyType(const QString &type) const
{
    QList<Manifest> out;
    for (const Manifest &m : m_manifests) {
        if (m.legacyType == type) out.append(m);
    }
    return out;
}

void Kernel::updateState(const QString &id, PluginState state)
{
    for (Manifest &m : m_manifests) {
        if (m.id == id) {
            m.state = state;
            return;
        }
    }
}

PluginState Kernel::stateOf(const QString &id) const
{
    if (const ProcessHost *host = m_hosts.value(id)) return host->state();
    if (const Manifest *m = findByIdPtr(id)) return m->state;
    return PluginState::Discovered;
}

bool Kernel::isRunning(const QString &id) const
{
    const ProcessHost *host = m_hosts.value(id);
    return host != nullptr && host->isRunning();
}

qint64 Kernel::pidOf(const QString &id) const
{
    const ProcessHost *host = m_hosts.value(id);
    return host ? host->pid() : 0;
}

QStringList Kernel::logLines(const QString &id) const
{
    return m_log->lines(id);
}

// ---------------------------------------------------------------------------
// 运行期
// ---------------------------------------------------------------------------

bool Kernel::start(const QString &id, QString *error)
{
    const Manifest *m = findByIdPtr(id);
    if (m == nullptr) {
        if (error) *error = QStringLiteral("找不到插件：%1").arg(id);
        return false;
    }
    if (!m->valid) {
        if (error) *error = m->error.isEmpty() ? QStringLiteral("插件信息无效") : m->error;
        return false;
    }
    if (!m->isProcess()) {
        if (error) *error = QStringLiteral("内置插件没有独立进程");
        return false;
    }

    if (ProcessHost *existing = m_hosts.value(id)) {
        if (existing->isRunning()) {
            if (error) *error = QStringLiteral("插件已在运行（pid=%1）").arg(existing->pid());
            return false;
        }
        // 上次的实例已经结束：重建，保持状态机干净
        m_hosts.remove(id);
        existing->killNow();
        existing->deleteLater();
    }

    auto *host = new ProcessHost(*m, m_log, this);

    connect(host, &ProcessHost::stateChanged, this,
            [this, id](PluginState state, const QString &detail) {
                updateState(id, state);
                emit pluginStateChanged(id, state, detail);
            });
    connect(host, &ProcessHost::handshaked, this,
            [this, id](const QJsonObject &hello) {
                emit pluginHandshaked(id, hello);
            });
    connect(host, &ProcessHost::rpcNotification, this,
            [this, id](const QString &method, const QJsonObject &params) {
                handlePluginNotification(id, method, params);
            });

    m_hosts.insert(id, host);
    return host->start(error);
}

bool Kernel::startByDir(const QString &dir, QString *error)
{
    const QString target = QDir::cleanPath(dir);
    for (const Manifest &m : m_manifests) {
        if (QDir::cleanPath(m.dir) == target) return start(m.id, error);
    }
    if (error) *error = QStringLiteral("找不到插件目录：%1").arg(dir);
    return false;
}

void Kernel::stop(const QString &id)
{
    if (ProcessHost *host = m_hosts.value(id)) host->stop();
}

bool Kernel::restart(const QString &id, QString *error)
{
    if (ProcessHost *host = m_hosts.value(id)) {
        host->killNow();
    }
    return start(id, error);
}

void Kernel::stopAll()
{
    for (ProcessHost *host : m_hosts) {
        if (host) host->killNow();
    }
}

void Kernel::handlePluginNotification(const QString &id, const QString &method,
                                      const QJsonObject &params)
{
    if (method == QLatin1String(methods::kHostLog)) {
        const QString level = params.value(QStringLiteral("level")).toString();
        const QString message = params.value(QStringLiteral("message")).toString();
        m_log->append(id,
                      QStringLiteral("[%1] %2").arg(level.isEmpty() ? QStringLiteral("info") : level,
                                                    message),
                      level == QLatin1String("error") || level == QLatin1String("warn"));
        return;
    }

    // M0.5 只认 host.log；其余方法在 M2 的 RpcDispatcher 里实现
    m_log->append(id, QStringLiteral("[内核] 暂未实现的方法：%1（M2）").arg(method), true);
}

QString Kernel::expandPath(const QString &path)
{
    QString out = path;

    // 变量表来自 shared/plugin-api.h，与文档同源，避免代码与文档各写一份
    for (const char *name : kPathVariables) {
        const QString value = qEnvironmentVariable(name);
        if (value.isEmpty()) continue;
        out.replace(QLatin1Char('%') + QString::fromLatin1(name) + QLatin1Char('%'),
                    value, Qt::CaseInsensitive);
    }

    return out;
}

} // namespace xpr
