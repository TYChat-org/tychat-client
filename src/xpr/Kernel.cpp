#include "xpr/Kernel.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QPointer>
#include <QJsonArray>
#include <QPair>
#include <QSet>
#include <QStringList>
#include <QTimer>

#include <algorithm>
#include <functional>
#include <utility>

#include "plugin-api.h"
#include "xpr/EventBus.h"
#include "xpr/HealthMonitor.h"
#include "xpr/ManifestValidator.h"
#include "xpr/PipelineService.h"
#include "xpr/PluginLog.h"
#include "xpr/ProcessHost.h"
#include "xpr/RpcChannel.h"
#include "xpr/RpcDispatcher.h"
#include "xpr/TrustGate.h"

namespace xpr {

namespace {

QString pluginStateName(PluginState s)
{
    switch (s) {
    case PluginState::Discovered: return QStringLiteral("已发现");
    case PluginState::Validated: return QStringLiteral("已校验");
    case PluginState::Disabled: return QStringLiteral("已禁用");
    case PluginState::Armed: return QStringLiteral("可启动");
    case PluginState::Starting: return QStringLiteral("启动中");
    case PluginState::Handshaking: return QStringLiteral("握手中");
    case PluginState::Ready: return QStringLiteral("已就绪");
    case PluginState::Legacy: return QStringLiteral("Legacy（无 RPC）");
    case PluginState::NeedsRestart: return QStringLiteral("需要重启");
    case PluginState::Stopping: return QStringLiteral("停止中");
    case PluginState::Stopped: return QStringLiteral("已停止");
    case PluginState::Crashed: return QStringLiteral("已崩溃");
    case PluginState::Failed: return QStringLiteral("失败");
    case PluginState::Removed: return QStringLiteral("已移除");
    case PluginState::Rejected: return QStringLiteral("已拒绝");
    }
    return QStringLiteral("未知");
}

/** 宿主→插件的 UI 请求（HostUiAction / HostPanelPull / HostCommandInvoke）超时 */
constexpr int kUiRequestTimeoutMs = 5000;

/** 插件间能力调用（HostCapabilityCall → HostCapabilityInvoke）超时 */
constexpr int kCapabilityTimeoutMs = 5000;

} // namespace

Kernel::Kernel(QObject *parent)
    : QObject(parent)
    , m_log(new PluginLog(2000, this))
{
    m_trace = (qEnvironmentVariable("XPR_TRACE") == QLatin1String("1"));
    connect(m_log, &PluginLog::lineAppended, this,
            [this](const QString &id, const QString &line, bool isError) {
                emit pluginLogAppended(id, line, isError);
            });

    // ---- 扫描服务：后台线程池校验目录；Kernel 只做结果对账 ----
    m_scanner = new PluginScanner(this);
    connect(m_scanner, &PluginScanner::scanStarted, this, &Kernel::scanStarted);
    connect(m_scanner, &PluginScanner::scanned, this,
            [this](int, const QVector<ScanItem> &items) {
                applyResults(items);
                emit scanned(count());
                emit scanFinished(count());
            });

    // ---- 事件总线与 RPC 分发（M2）----
    m_bus = new EventBus(this);
    connect(m_bus, &EventBus::deliver, this, &Kernel::deliverEvent);

    m_dispatcher = new RpcDispatcher(this);
    connect(m_dispatcher, &RpcDispatcher::permissionRecorded, this,
            [this](const QString &pluginId, const QString &method, const QString &permission, bool ok) {
                m_audit.record(pluginId, method, permission, ok);
            });
    m_dispatcher->setLog(m_log);
    connect(m_dispatcher, &RpcDispatcher::panelUpdated, this, &Kernel::onPanelUpdated);

    // ---- 消息管道服务（M4；Pipeline 实例归 Kernel 所有）----
    m_pipelineService = std::make_unique<PipelineService>(new Pipeline(this), m_log);
    m_pipelineService->setSources(
        [this]() -> const QList<Manifest> & { return m_manifests; },
        [this](const QString &id) -> ProcessHost * { return m_hosts.value(id); });

    // ---- 信任门面（M4.5）----
    m_trustGate = std::make_unique<TrustGate>();
    m_dispatcher->setTrustStore(m_trustGate->store());

    // ---- 存活检查服务（M5）----
    m_health = new HealthMonitor(m_log, this);
    m_health->setSources(
        [this]() -> const QHash<QString, ProcessHost *> & { return m_hosts; },
        [this](const QString &id, int callId,
               std::function<void(bool, const QJsonObject &)> cb) {
            m_pipelineService->track(id, callId, std::move(cb));
        });
    m_health->start();

    connect(m_dispatcher, &RpcDispatcher::stopRequested, this, [this](const QString &id) {
        m_log->append(id, QStringLiteral("[内核] 插件请求停止自己"));
        stop(id);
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
// 扫描与对账（扫描本身在 PluginScanner）
// ---------------------------------------------------------------------------

int Kernel::scan(const QString &appDir)
{
    applyResults(m_scanner->scanSync(appDir));
    emit scanned(count());
    return count();
}

void Kernel::scanAsync(const QString &appDir)
{
    m_scanner->scanAsync(appDir);
}

void Kernel::applyResults(const QVector<ScanItem> &batch)
{
    // 增量对账（reconcile）：不能简单清空重建。
    // 面板每次刷新都会扫描，清空会把运行中的实例变成孤儿。
    QHash<QString, Manifest> previous;
    for (const Manifest &m : m_manifests) previous.insert(m.id, m);

    m_manifests.clear();
    m_rejections.clear();
    m_removedIds.clear();

    for (const ScanItem &slot : batch) {
        if (!slot.ready) continue;

        const Manifest &m = slot.manifest;
        if (!m.valid) {
            const Rejection r{ slot.dir, m.error.isEmpty() ? slot.reason : m.error };
            m_rejections.append(r);
            emit manifestRejected(r.dir, r.reason);
            continue;
        }

        if (findByIdPtr(m.id) != nullptr) {
            const Rejection r{ slot.dir, QStringLiteral("插件 id 重复：%1").arg(m.id) };
            m_rejections.append(r);
            emit manifestRejected(r.dir, r.reason);
            continue;
        }

        // 同一 id：内容指纹没变就保留实例状态；变了（含代码/脚本变化）标记 NeedsRestart
        Manifest entry = m;
        const auto it = previous.constFind(entry.id);
        if (it != previous.constEnd()) {
            entry.state = (it->manifestHash == entry.manifestHash)
                              ? it->state
                              : PluginState::NeedsRestart;
        } else {
            entry.state = PluginState::Armed;
        }

        m_manifests.append(entry);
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
        m_bus->unsubscribe(it.key());
    }

    // 把运行中实例的真实状态写回清单（NeedsRestart 是待办提醒，不被覆盖）
    for (Manifest &m : m_manifests) {
        if (m.state == PluginState::NeedsRestart) continue;
        if (ProcessHost *host = m_hosts.value(m.id)) m.state = host->state();
    }

    rejectDependencyCycles();
}

void Kernel::rejectDependencyCycles()
{
    const QList<QPair<QString, QString>> rejected = removeDependencyCycles(&m_manifests);
    for (const auto &r : rejected) {
        const Rejection rej{ r.first, r.second };
        m_rejections.append(rej);
        emit manifestRejected(rej.dir, rej.reason);
    }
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

    // requires.plugins 强制：每个依赖都必须存在、有效且已 Ready；
    // 否则拒绝启动并明确提示原因（不进入启动流程，也不会被拉起进程）
    for (const QString &dep : m->requiresPlugins) {
        const Manifest *dm = findByIdPtr(dep);
        if (dm == nullptr) {
            if (error) *error = QStringLiteral("依赖插件未安装：%1").arg(dep);
            return false;
        }
        if (!dm->valid) {
            if (error) *error = QStringLiteral("依赖插件无效：%1").arg(dep);
            return false;
        }
        const PluginState ds = stateOf(dep);
        if (ds != PluginState::Ready) {
            if (error) {
                *error = QStringLiteral("依赖插件未就绪：%1（当前状态：%2）；请先启动该依赖插件")
                             .arg(dep, pluginStateName(ds));
            }
            return false;
        }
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
                // 进程不再可通信时立刻退订，避免往已关闭的通道写事件
                if (state == PluginState::Stopped || state == PluginState::Crashed
                    || state == PluginState::Failed || state == PluginState::Legacy) {
                    m_bus->unsubscribe(id);
                    if (m_health) m_health->reset(id);
                    // 依赖级联：依赖 id 的插件不能继续运行（递归由被停插件的状态变化传播）
                    if (state == PluginState::Stopped || state == PluginState::Crashed
                        || state == PluginState::Failed) {
                        cascadeStopDependents(id);
                    }
                }
                updateState(id, state);
                emit pluginStateChanged(id, state, detail);

                // PluginError：插件进入 Failed / Crashed 时通知订阅者
                if (state == PluginState::Failed || state == PluginState::Crashed) {
                    QJsonObject payload;
                    payload.insert(QStringLiteral("pluginId"), id);
                    payload.insert(QStringLiteral("code"),
                                   state == PluginState::Failed ? QStringLiteral("failed")
                                                                : QStringLiteral("crashed"));
                    payload.insert(QStringLiteral("message"), detail);
                    publish(QStringLiteral("PluginError"), payload);
                }

                // restart()：等优雅停止完成后再拉起新进程
                if (state == PluginState::Stopped && m_restartAfterStop.remove(id)) {
                    QTimer::singleShot(0, this, [this, id] {
                        QString err;
                        if (!start(id, &err)) {
                            m_log->append(id, QStringLiteral("[内核] 重启失败：%1").arg(err), true);
                        }
                    });
                }
            });
    connect(host, &ProcessHost::handshaked, this,
            [this, id](const QJsonObject &hello) {
                onHandshake(id, hello);
                emit pluginHandshaked(id, hello);
            });
    connect(host, &ProcessHost::rpcRequest, this,
            [this, id](const QString &method, const QJsonValue &reqId, const QJsonObject &params) {
                ProcessHost *h = m_hosts.value(id);
                if (!h || !h->channel()) return;
                if (m_trace) {
                    m_log->append(id, QStringLiteral("[trace] ← %1 (id=%2)")
                                          .arg(method, reqId.toVariant().toString()), false);
                }
                // 插件间能力调用由 Kernel 直接处理（需要能力表与信任判定）
                if (method == QLatin1String(methods::kHostCapabilityList)
                    || method == QLatin1String(methods::kHostCapabilityCall)) {
                    handleCapabilityRpc(id, method, reqId, params, h->channel());
                    return;
                }
                m_dispatcher->handle(id, method, reqId, params, h->channel(), findById(id));
            });
    connect(host, &ProcessHost::rpcCallFinished, this,
            [this, id](int callId, const QJsonValue &result, int code, const QString &message) {
                if (m_trace) {
                    m_log->append(id,
                                  QStringLiteral("[trace] %1 callId=%2%3")
                                      .arg(code == 0 ? QStringLiteral("✓") : QStringLiteral("✗"))
                                      .arg(callId)
                                      .arg(code == 0 ? QString() : QStringLiteral("：") + message),
                                  code != 0);
                }
                if (m_pipelineService) {
                    m_pipelineService->finishCall(id, callId, result, code, message);
                }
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
    // 用户主动停止：取消可能正在排队的自动重启，避免「重启过程中点停止又被拉起」
    m_restartAfterStop.remove(id);
    m_bus->unsubscribe(id);
    if (ProcessHost *host = m_hosts.value(id)) host->stop();
}

void Kernel::cascadeStopDependents(const QString &id)
{
    QStringList dependents;
    for (const Manifest &m : m_manifests) {
        if (m.requiresPlugins.contains(id) && m.id != id) dependents.append(m.id);
    }
    for (const QString &depId : dependents) {
        const PluginState s = stateOf(depId);
        // 只在仍处于可运行/启动路径上时停（Stopping 说明已经在停，不重复触发）
        if (s == PluginState::Ready || s == PluginState::Starting
            || s == PluginState::Handshaking) {
            m_log->append(depId,
                          QStringLiteral("[内核] 依赖插件 %1 已停止，级联停止").arg(id), false);
            stop(depId);
        }
    }
}

// ---------------------------------------------------------------------------
// 事件与 RPC（M2）
// ---------------------------------------------------------------------------

void Kernel::setHostCallbacks(const HostCallbacks &callbacks)
{
    m_callbacks = callbacks;
    m_dispatcher->setCallbacks(callbacks);
}

void Kernel::publish(const QString &topic, const QJsonObject &payload)
{
    m_bus->publish(topic, payload);
}

void Kernel::publishSticky(const QString &topic, const QJsonObject &payload)
{
    m_bus->publishSticky(topic, payload);
}

void Kernel::onHandshake(const QString &id, const QJsonObject &hello)
{
    Q_UNUSED(hello);

    const Manifest *m = findByIdPtr(id);
    if (m == nullptr) return;

    // 1. 按清单订阅事件
    m_bus->subscribe(id, m->subscriptions);

    // 2. 下发 HostWelcome
    ProcessHost *host = m_hosts.value(id);
    if (!host || !host->channel()) return;

    QJsonObject params;
    params.insert(QStringLiteral("apiVersion"), kApiVersion);
    params.insert(QStringLiteral("pluginId"), id);
    params.insert(QStringLiteral("permissions"), QJsonArray::fromStringList(m->permissions));
    params.insert(QStringLiteral("capabilities"), QJsonArray::fromStringList(m->capabilities));

    const QStringList slotNames = {
        QString::fromLatin1(slotIds::kMenuServices),
        QString::fromLatin1(slotIds::kMenuTray),
        QString::fromLatin1(slotIds::kTabsRight),
        QString::fromLatin1(slotIds::kStatusBarLeft),
        QString::fromLatin1(slotIds::kStatusBarRight),
        QString::fromLatin1(slotIds::kComposerToolbar),
    };
    params.insert(QStringLiteral("slots"), QJsonArray::fromStringList(slotNames));

    host->channel()->sendNotification(QString::fromLatin1(methods::kHostWelcome), params);

    m_log->append(id, QStringLiteral("[内核] 握手完成，已订阅 %1 个主题")
                          .arg(m->subscriptions.size()));
}

void Kernel::onPanelUpdated(const QString &pluginId, const QJsonObject &payload)
{
    const QString panelId = payload.value(QStringLiteral("panelId")).toString();
    if (!panelId.isEmpty()) {
        m_panelData.insert(pluginId + QLatin1Char('/') + panelId, payload);
    }
    emit panelUpdated(pluginId, payload);
}

QJsonObject Kernel::panelData(const QString &pluginId, const QString &panelId) const
{
    return m_panelData.value(pluginId + QLatin1Char('/') + panelId);
}

bool Kernel::invokeUiAction(const QString &pluginId, const QString &slot, const QString &actionId,
                            const QJsonObject &context,
                            std::function<void(bool, const QJsonObject &)> done)
{
    if (actionId.isEmpty() || !m_pipelineService) return false;
    ProcessHost *host = m_hosts.value(pluginId);
    if (!host || host->state() != PluginState::Ready || !host->channel()) return false;

    QJsonObject params;
    params.insert(QStringLiteral("slot"), slot);
    params.insert(QStringLiteral("actionId"), actionId);
    if (!context.isEmpty()) params.insert(QStringLiteral("context"), context);

    const int callId = host->channel()->call(QString::fromLatin1(methods::kHostUiAction), params,
                                             kUiRequestTimeoutMs);
    if (m_trace) {
        m_log->append(pluginId,
                      QStringLiteral("[trace] → HostUiAction #%1").arg(callId), false);
    }
    m_pipelineService->track(pluginId, callId, [done](bool ok, const QJsonObject &result) {
        if (done) done(ok, result);
    });
    return true;
}

bool Kernel::pullPanel(const QString &pluginId, const QString &panelId,
                       std::function<void(bool, const QJsonObject &)> done)
{
    if (panelId.isEmpty() || !m_pipelineService) return false;
    ProcessHost *host = m_hosts.value(pluginId);
    if (!host || host->state() != PluginState::Ready || !host->channel()) return false;

    QJsonObject params;
    params.insert(QStringLiteral("panelId"), panelId);
    const int callId = host->channel()->call(QString::fromLatin1(methods::kHostPanelPull), params,
                                             kUiRequestTimeoutMs);
    if (m_trace) {
        m_log->append(pluginId,
                      QStringLiteral("[trace] → HostPanelPull #%1").arg(callId), false);
    }
    m_pipelineService->track(pluginId, callId, [done](bool ok, const QJsonObject &result) {
        if (done) done(ok, result);
    });
    return true;
}

QList<CommandInfo> Kernel::commands() const
{
    QList<CommandInfo> out;
    QSet<QString> seen;
    for (const Manifest &m : m_manifests) {
        if (!m.valid) continue;
        for (const CommandContribution &c : m.commands) {
            const QString name = c.name.toLower();
            if (name.isEmpty() || seen.contains(name)) continue;
            // 声明了 permission 的命令：未授权不列出（补全里不出现，调用也会被拒）
            if (!c.permission.isEmpty() && !isAuthorized(m.id, c.permission)) continue;
            CommandInfo info;
            info.name = name;
            info.description = c.description;
            info.argsHint = c.argsHint;
            info.permission = c.permission;
            info.pluginId = m.id;
            out.append(info);
            seen.insert(name);
        }
    }
    std::sort(out.begin(), out.end(), [](const CommandInfo &a, const CommandInfo &b) {
        return a.name < b.name;
    });
    return out;
}

bool Kernel::invokeCommand(const QString &pluginId, const QString &command, const QString &args,
                           const QString &conversationId,
                           std::function<void(bool, const QJsonObject &)> done)
{
    if (command.isEmpty() || !m_pipelineService) return false;
    const Manifest *m = findByIdPtr(pluginId);
    if (!m) return false;

    // 权限双保险：命令必须在该插件清单里声明过；声明了 permission 的须已被授予
    bool declared = false;
    for (const CommandContribution &c : m->commands) {
        if (c.name.compare(command, Qt::CaseInsensitive) != 0) continue;
        declared = true;
        if (!c.permission.isEmpty() && !isAuthorized(pluginId, c.permission)) return false;
        break;
    }
    if (!declared) return false;

    ProcessHost *host = m_hosts.value(pluginId);
    if (!host || host->state() != PluginState::Ready || !host->channel()) return false;

    QJsonObject params;
    params.insert(QStringLiteral("command"), command);
    params.insert(QStringLiteral("args"), args);
    if (!conversationId.isEmpty()) params.insert(QStringLiteral("conversationId"), conversationId);

    const int callId = host->channel()->call(QString::fromLatin1(methods::kHostCommandInvoke), params,
                                             kUiRequestTimeoutMs);
    if (m_trace) {
        m_log->append(pluginId,
                      QStringLiteral("[trace] → HostCommandInvoke #%1").arg(callId), false);
    }
    m_pipelineService->track(pluginId, callId, [done](bool ok, const QJsonObject &result) {
        if (done) done(ok, result);
    });
    return true;
}

QList<MessageActionInfo> Kernel::messageActions() const
{
    QList<MessageActionInfo> out;
    QSet<QString> seen;
    for (const Manifest &m : m_manifests) {
        if (!m.valid) continue;
        for (const MessageActionContribution &a : m.messageActions) {
            const QString id = a.id.toLower();
            if (id.isEmpty() || seen.contains(id)) continue;
            if (!a.permission.isEmpty() && !isAuthorized(m.id, a.permission)) continue;
            MessageActionInfo info;
            info.id = id;
            info.title = a.title;
            info.permission = a.permission;
            info.pluginId = m.id;
            out.append(info);
            seen.insert(id);
        }
    }
    return out;
}

bool Kernel::invokeMessageAction(const QString &pluginId, const QString &action, const QJsonObject &message,
                                 std::function<void(bool, const QJsonObject &)> done)
{
    if (action.isEmpty() || !m_pipelineService) return false;
    const Manifest *m = findByIdPtr(pluginId);
    if (!m) return false;

    bool declared = false;
    for (const MessageActionContribution &a : m->messageActions) {
        if (a.id.compare(action, Qt::CaseInsensitive) != 0) continue;
        declared = true;
        if (!a.permission.isEmpty() && !isAuthorized(pluginId, a.permission)) return false;
        break;
    }
    if (!declared) return false;

    ProcessHost *host = m_hosts.value(pluginId);
    if (!host || host->state() != PluginState::Ready || !host->channel()) return false;

    QJsonObject params;
    params.insert(QStringLiteral("action"), action);
    params.insert(QStringLiteral("message"), message);
    const int callId = host->channel()->call(QString::fromLatin1(methods::kHostMessageAction), params,
                                             kUiRequestTimeoutMs);
    if (m_trace) {
        m_log->append(pluginId,
                      QStringLiteral("[trace] → HostMessageAction #%1").arg(callId), false);
    }
    m_pipelineService->track(pluginId, callId, [done](bool ok, const QJsonObject &result) {
        if (done) done(ok, result);
    });
    return true;
}

bool Kernel::invokeCardAction(const QString &pluginId, const QString &action, const QString &messageId,
                              const QString &conversationId, const QJsonObject &values,
                              std::function<void(bool, const QJsonObject &)> done)
{
    if (pluginId.isEmpty() || action.isEmpty() || !m_pipelineService) return false;
    ProcessHost *host = m_hosts.value(pluginId);
    if (!host || host->state() != PluginState::Ready || !host->channel()) return false;

    QJsonObject params;
    params.insert(QStringLiteral("action"), action);
    params.insert(QStringLiteral("messageId"), messageId);
    params.insert(QStringLiteral("conversationId"), conversationId);
    if (!values.isEmpty()) params.insert(QStringLiteral("values"), values);
    const int callId = host->channel()->call(QString::fromLatin1(methods::kHostCardAction), params,
                                             kUiRequestTimeoutMs);
    if (m_trace) {
        m_log->append(pluginId,
                      QStringLiteral("[trace] → HostCardAction #%1").arg(callId), false);
    }
    m_pipelineService->track(pluginId, callId, [done](bool ok, const QJsonObject &result) {
        if (done) done(ok, result);
    });
    return true;
}

QList<CapabilityInfo> Kernel::capabilityProviders() const
{
    QList<CapabilityInfo> out;
    QSet<QString> seen;
    for (const Manifest &m : m_manifests) {
        if (!m.valid) continue;
        // 只认显式声明（顶层 capabilities / contributes.capabilities）；
        // legacy type 自动派生的 ServiceServer/tool/builtin 不是可调用能力
        for (const QString &cap : m.declaredCapabilities) {
            if (cap.isEmpty() || seen.contains(cap)) continue; // 同名能力：先扫描到者生效（冲突忽略后到者）
            seen.insert(cap);
            out.append(CapabilityInfo{ cap, m.id });
        }
    }
    return out;
}

void Kernel::handleCapabilityRpc(const QString &pluginId, const QString &method,
                                 const QJsonValue &id, const QJsonObject &params, RpcChannel *channel)
{
    if (!channel) return;

    if (method == QLatin1String(methods::kHostCapabilityList)) {
        QJsonArray arr;
        for (const CapabilityInfo &c : capabilityProviders()) {
            QJsonObject o;
            o.insert(QStringLiteral("name"), c.name);
            o.insert(QStringLiteral("pluginId"), c.pluginId);
            o.insert(QStringLiteral("ready"), stateOf(c.pluginId) == PluginState::Ready);
            arr.append(o);
        }
        QJsonObject result;
        result.insert(QStringLiteral("capabilities"), arr);
        channel->sendResult(id, result);
        return;
    }

    // HostCapabilityCall：调用方必须已被信任且授予 CapabilityCall 权限
    if (!isAuthorized(pluginId, permissions::kCapabilityCall)) {
        QJsonObject data;
        data.insert(QStringLiteral("required"), QString::fromLatin1(permissions::kCapabilityCall));
        channel->sendError(id, errors::kPermissionDenied,
                           QStringLiteral("未被授予权限：CapabilityCall"), data);
        return;
    }

    const QString capability = params.value(QStringLiteral("capability")).toString();
    if (capability.isEmpty()) {
        channel->sendError(id, errors::kInvalidParams, QStringLiteral("缺 capability"));
        return;
    }

    QString providerId;
    const QList<CapabilityInfo> all = capabilityProviders();
    for (const CapabilityInfo &c : all) {
        if (c.name == capability) {
            providerId = c.pluginId;
            break;
        }
    }
    if (providerId.isEmpty()) {
        channel->sendError(id, errors::kNotFound,
                           QStringLiteral("能力不存在：%1").arg(capability));
        return;
    }
    if (providerId == pluginId) {
        // 重入保护：禁止插件调用自己的能力（避免直接自递归）
        channel->sendError(id, errors::kInvalidState,
                           QStringLiteral("不能调用自己提供的能力：%1").arg(capability));
        return;
    }
    ProcessHost *host = m_hosts.value(providerId);
    if (!host || host->state() != PluginState::Ready || !host->channel()) {
        channel->sendError(id, errors::kNotFound,
                           QStringLiteral("能力暂不可用（提供者未就绪）：%1（%2）")
                               .arg(capability, providerId));
        return;
    }

    QJsonObject p;
    p.insert(QStringLiteral("capability"), capability);
    p.insert(QStringLiteral("params"), params.value(QStringLiteral("params")));
    p.insert(QStringLiteral("caller"), pluginId);

    const int callId = host->channel()->call(QString::fromLatin1(methods::kHostCapabilityInvoke), p,
                                             kCapabilityTimeoutMs);
    if (m_trace) {
        m_log->append(providerId,
                      QStringLiteral("[trace] → HostCapabilityInvoke #%1").arg(callId), false);
    }
    const QPointer<RpcChannel> callerCh(channel);
    m_pipelineService->track(providerId, callId,
                             [callerCh, id](bool ok, const QJsonObject &result) {
        if (!callerCh) return;
        if (ok) {
            callerCh->sendResult(id, result);
        } else {
            callerCh->sendError(id, errors::kTimeout,
                                QStringLiteral("能力调用失败：提供者超时或出错"));
        }
    });
}

// ---------------------------------------------------------------------------
// 信任（M4.5；门面委托 TrustGate）
// ---------------------------------------------------------------------------

void Kernel::setTrustStore(TrustStore *store)
{
    if (!store || !m_trustGate) return;
    m_trustGate->setStore(store);
    if (m_dispatcher) m_dispatcher->setTrustStore(m_trustGate->store());
}

QJsonObject Kernel::resourceReport() const
{
    QJsonObject all;
    for (const Manifest &m : m_manifests) {
        QJsonObject o;
        const auto it = m_hosts.constFind(m.id);
        if (it != m_hosts.constEnd() && *it) o = (*it)->resourceUsage();
        o.insert(QStringLiteral("state"), int(stateOf(m.id)));
        all.insert(m.id, o);
    }
    return all;
}

TrustInfo Kernel::trustInfo(const QString &id) const
{
    TrustInfo info;
    const Manifest *m = findByIdPtr(id);
    if (!m || !m_trustGate) return info;
    return m_trustGate->info(id, *m);
}

void Kernel::trust(const QString &id)
{
    const Manifest *m = findByIdPtr(id);
    if (!m || !m_trustGate) return;
    trustWithGrants(id, m->permissions);
}

void Kernel::trustWithGrants(const QString &id, const QStringList &grants)
{
    const Manifest *m = findByIdPtr(id);
    if (!m || !m_trustGate) return;

    m_trustGate->trustWithGrants(id, *m, grants);

    QStringList allowed;
    for (const QString &g : grants) {
        if (m->permissions.contains(g) && !allowed.contains(g)) allowed.append(g);
    }
    QStringList skipped;
    for (const QString &g : m->permissions) {
        if (!allowed.contains(g)) skipped.append(g);
    }
    QString line = QStringLiteral("[信任] 已授权 %1/%2 项权限（内容指纹 %3）")
                       .arg(allowed.size())
                       .arg(m->permissions.size())
                       .arg(m->manifestHash.left(12));
    if (!skipped.isEmpty()) line += QStringLiteral("；未授权：%1").arg(skipped.join(QStringLiteral(", ")));
    m_log->append(id, line, false);
}

void Kernel::revokeTrust(const QString &id)
{
    if (!m_trustGate) return;
    m_trustGate->revoke(id);
    m_log->append(id, QStringLiteral("[信任] 已撤销，权限全部失效"), false);
}

bool Kernel::isAuthorized(const QString &id, const QString &permission) const
{
    const Manifest *m = findByIdPtr(id);
    if (!m || !m_trustGate) return false;
    return m_trustGate->isAuthorized(id, *m, permission);
}

// ---------------------------------------------------------------------------
// 消息管道（M4；委托 PipelineService，Pipeline 实例由 Kernel 持有）
// ---------------------------------------------------------------------------

void Kernel::runPipeline(Pipeline::Stage stage, const QJsonObject &message, int budgetMs,
                         std::function<void(const Pipeline::Result &)> done)
{
    if (m_pipelineService) m_pipelineService->run(stage, message, budgetMs, std::move(done));
}

bool Kernel::pipelineBusy() const
{
    return m_pipelineService && m_pipelineService->isBusy();
}

Pipeline *Kernel::pipeline() const
{
    return m_pipelineService ? m_pipelineService->pipeline() : nullptr;
}

// ---------------------------------------------------------------------------
// 事件投递 / 重启 / 其它
// ---------------------------------------------------------------------------

void Kernel::deliverEvent(const QString &pluginId, const QString &topic, const QJsonObject &payload)
{
    ProcessHost *host = m_hosts.value(pluginId);
    if (!host || !host->channel()) return;

    QJsonObject params;
    params.insert(QStringLiteral("topic"), topic);
    params.insert(QStringLiteral("payload"), payload);
    params.insert(QStringLiteral("ts"), QDateTime::currentMSecsSinceEpoch());

    host->channel()->sendNotification(QString::fromLatin1(methods::kHostEvent), params);
}

bool Kernel::restart(const QString &id, QString *error)
{
    if (ProcessHost *host = m_hosts.value(id)) {
        if (host->isRunning()) {
            // 走优雅停止（发 HostShutdown → 定时 terminate/kill），等 Stopped 后自动 start
            m_restartAfterStop.insert(id);
            host->stop();
            if (error) error->clear();
            return true;
        }
        host->killNow();
    }
    return start(id, error);
}

void Kernel::stopAll()
{
    m_restartAfterStop.clear();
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

    // M0.5 只认 HostLog；其余方法在 M2 的 RpcDispatcher 里实现
    m_log->append(id, QStringLiteral("[内核] 暂未实现的方法：%1（M2）").arg(method), true);
}

// ---------------------------------------------------------------------------
// 开发者模式（P1 §3.4）：--plugin-dev-dir 直接加载 + 文件指纹轮询自动重启 + RPC 追踪
// ---------------------------------------------------------------------------

void Kernel::setDevDirs(const QStringList &dirs)
{
    if (!m_scanner) return;
    m_scanner->setDevDirs(dirs);
    m_devLastHash.clear();
    if (dirs.isEmpty()) {
        if (m_devTimer) m_devTimer->stop();
        return;
    }
    if (!m_devTimer) {
        m_devTimer = new QTimer(this);
        m_devTimer->setInterval(1000);
        connect(m_devTimer, &QTimer::timeout, this, &Kernel::pollDevPlugins);
    }
    pollDevPlugins(); // 立即：加载 dev 插件（若已 scan 过）
    m_devTimer->start();
}

void Kernel::setTraceEnabled(bool enabled)
{
    m_trace = enabled;
    if (m_pipelineService) m_pipelineService->setTraceEnabled(enabled);
}

void Kernel::pollDevPlugins()
{
    if (!m_scanner) return;
    const QStringList dirs = m_scanner->devPluginDirs();
    if (dirs.isEmpty()) return;

    QHash<QString, QString> now;
    for (const QString &d : dirs) now.insert(QDir::cleanPath(d), pluginContentFingerprint(d));

    const bool first = m_devLastHash.isEmpty();
    const QHash<QString, QString> prev = m_devLastHash;
    m_devLastHash = now;

    if (!first) {
        bool changed = false;
        for (auto it = now.constBegin(); it != now.constEnd(); ++it) {
            if (prev.value(it.key()) != it.value()) {
                changed = true;
                break;
            }
        }
        if (!changed) return; // 目录内容指纹没变：1 s 轮询空跑，不重扫
    }

    // 重新扫描（包含 dev 目录）并对账
    const QString appDir = m_scanner->lastAppDir();
    if (!appDir.isEmpty()) {
        applyResults(m_scanner->scanSync(appDir));
        emit scanned(count());
    }
    if (first) return; // 首次只是加载 dev 插件，不自动重启

    // 内容变化的 dev 插件若正在运行 → 自动重启（重新握手）
    for (const Manifest &m : m_manifests) {
        const QString d = QDir::cleanPath(m.dir);
        if (!now.contains(d) || prev.value(d) == now.value(d)) continue;
        if (!isRunning(m.id)) continue;
        m_log->append(m.id, QStringLiteral("[内核] 开发目录内容变化，自动重启"), false);
        QString err;
        if (!restart(m.id, &err)) {
            m_log->append(m.id, QStringLiteral("[内核] 自动重启失败：%1").arg(err), true);
        }
    }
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
