#include "xpr/Kernel.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QMetaObject>
#include <QPointer>
#include <QProcess>
#include <QRunnable>
#include <QSet>
#include <QStringList>
#include <QThread>
#include <QThreadPool>
#include <QTimer>

#include <algorithm>
#include <functional>
#include <utility>

#include "plugin-api.h"
#include "xpr/EventBus.h"
#include "xpr/ManifestValidator.h"
#include "xpr/PluginLog.h"
#include "xpr/ProcessHost.h"
#include "xpr/RpcChannel.h"
#include "xpr/RpcDispatcher.h"

namespace xpr {

namespace {

/** 单个插件响应管道的上限：跨进程往返给到 80 ms，超出按 pass 放行 */
constexpr int kPipelinePluginTimeoutMs = 80;

/** HostPing 的存活判定窗口 */
constexpr int kPingTimeoutMs = 2000;

/** 存活检查间隔 */
constexpr int kPingIntervalMs = 30000;

/** HostPing 连续无响应达到这个次数：判定失联，终止进程并走重启/熔断 */
constexpr int kPingFailThreshold = 2;

/**
 * 后台任务：校验单个插件目录。
 *
 * 只做纯 IO/解析（读清单、canonical 路径、sha256），不碰 Kernel 的成员；
 * 结果通过队列连接回到主线程，由 Kernel::onDirScanned 汇总。
 */
class DirScanTask : public QRunnable
{
public:
    DirScanTask(const QPointer<Kernel> &kernel, int generation, int index, const QString &dir)
        : m_kernel(kernel)
        , m_generation(generation)
        , m_index(index)
        , m_dir(dir)
    {
        setAutoDelete(true);
    }

    void run() override
    {
        QString reason;
        Manifest manifest = validatePluginDir(m_dir, &reason);

        const QPointer<Kernel> kernel = m_kernel;
        if (!kernel) return;

        QMetaObject::invokeMethod(
            kernel.data(),
            [kernel, gen = m_generation, idx = m_index, manifest, reason]() {
                if (kernel) kernel->onDirScanned(gen, idx, manifest, reason);
            },
            Qt::QueuedConnection);
    }

private:
    QPointer<Kernel> m_kernel;
    int m_generation;
    int m_index;
    QString m_dir;
};

} // namespace

Kernel::Kernel(QObject *parent)
    : QObject(parent)
    , m_log(new PluginLog(2000, this))
{
    connect(m_log, &PluginLog::lineAppended, this,
            [this](const QString &id, const QString &line, bool isError) {
                emit pluginLogAppended(id, line, isError);
            });

    // 专用线程池：扫描是 IO 密集，4 线程足以覆盖磁盘并发度，再多只会互相排队
    m_pool = new QThreadPool(this);
    m_pool->setMaxThreadCount(qBound(1, QThread::idealThreadCount(), 4));

    // ---- 事件总线与 RPC 分发（M2）----
    m_bus = new EventBus(this);
    connect(m_bus, &EventBus::deliver, this, &Kernel::deliverEvent);

    m_dispatcher = new RpcDispatcher(this);
    m_dispatcher->setLog(m_log);
    connect(m_dispatcher, &RpcDispatcher::panelUpdated, this, &Kernel::onPanelUpdated);

    // ---- 消息管道（M4）----
    m_pipeline = new Pipeline(this);
    m_pipeline->setParticipantProvider([this](Pipeline::Stage stage) {
        return pipelineParticipants(stage);
    });
    m_pipeline->setInvoker([this](const QString &pluginId, Pipeline::Stage stage,
                                  const QJsonObject &message,
                                  std::function<void(const QJsonObject &)> callback) {
        invokePipelinePlugin(pluginId, stage, message, std::move(callback));
    });

    // ---- 信任存储（M4.5）----
    m_ownedTrust = new SettingsTrustStore();
    m_trust = m_ownedTrust;
    m_dispatcher->setTrustStore(m_trust);

    // ---- 存活检查（M5）----
    m_pingTimer = new QTimer(this);
    m_pingTimer->setInterval(kPingIntervalMs);
    connect(m_pingTimer, &QTimer::timeout, this, &Kernel::pingReadyPlugins);
    m_pingTimer->start();
    connect(m_dispatcher, &RpcDispatcher::stopRequested, this, [this](const QString &id) {
        m_log->append(id, QStringLiteral("[内核] 插件请求停止自己"));
        stop(id);
    });
}

Kernel::~Kernel()
{
    if (m_pool) {
        m_pool->clear();            // 丢弃尚未开始的任务
        m_pool->waitForDone(5000);  // 等在跑的任务收尾，避免回调打到已析构对象
    }
    stopAll();
    delete m_ownedTrust;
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

QList<QString> Kernel::enumeratePluginDirs(const QString &appDir)
{
    QList<QString> out;

    const QString base = pluginDirOf(appDir);
    QDir dir(base);
    if (!dir.exists()) return out;

    const QFileInfoList subs = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &sub : subs) {
        const QString folderName = sub.fileName();

        // 跳过隐藏目录（含 .backups）与被禁用的插件（目录名加 _disabled_ 前缀）
        if (folderName.startsWith(QLatin1Char('.'))) continue;
        if (folderName.startsWith(QStringLiteral("_disabled_"), Qt::CaseInsensitive)) continue;

        const QString manifest = QDir(sub.absoluteFilePath()).absoluteFilePath(QStringLiteral("plugin.json"));
        if (!QFileInfo::exists(manifest)) continue;

        out.append(sub.absoluteFilePath());
    }
    return out;
}

int Kernel::scan(const QString &appDir)
{
    // 作废进行中的异步扫描：同步调用意味着调用方要立刻拿到结果
    ++m_scanGeneration;
    m_scanning = false;

    const QList<QString> dirs = enumeratePluginDirs(appDir);

    QVector<DirResult> batch(dirs.size());
    for (int i = 0; i < dirs.size(); ++i) {
        batch[i].dir = dirs[i];
        batch[i].manifest = validatePluginDir(dirs[i], &batch[i].reason);
        batch[i].ready = true;
    }

    applyResults(batch);
    emit scanned(count());
    return count();
}

void Kernel::scanAsync(const QString &appDir)
{
    const int generation = ++m_scanGeneration;

    const QList<QString> dirs = enumeratePluginDirs(appDir);

    m_scanSlots.clear();
    m_scanSlots.resize(dirs.size());
    for (int i = 0; i < dirs.size(); ++i) m_scanSlots[i].dir = dirs[i];

    m_pendingScanCount = dirs.size();
    m_scanning = true;
    emit scanStarted();

    if (dirs.isEmpty()) {
        finishAsyncScan(generation);
        return;
    }

    // 每个目录一个任务，结果按 index 回填，保证合并顺序与目录排序一致
    const QPointer<Kernel> self(this);
    for (int i = 0; i < dirs.size(); ++i) {
        m_pool->start(new DirScanTask(self, generation, i, dirs[i]));
    }
}

void Kernel::onDirScanned(int generation, int index, Manifest manifest, const QString &reason)
{
    if (generation != m_scanGeneration) return; // 过期批次，丢弃
    if (index < 0 || index >= m_scanSlots.size()) return;

    m_scanSlots[index].manifest = std::move(manifest);
    m_scanSlots[index].reason = reason;
    m_scanSlots[index].ready = true;

    if (--m_pendingScanCount > 0) return;
    finishAsyncScan(generation);
}

void Kernel::finishAsyncScan(int generation)
{
    if (generation != m_scanGeneration) return;

    m_scanning = false;
    applyResults(m_scanSlots);

    emit scanned(count());
    emit scanFinished(count());
}

void Kernel::applyResults(const QVector<DirResult> &batch)
{
    // 增量对账（reconcile）：不能简单清空重建。
    // 面板每次刷新都会扫描，清空会把运行中的实例变成孤儿。
    QHash<QString, Manifest> previous;
    for (const Manifest &m : m_manifests) previous.insert(m.id, m);

    m_manifests.clear();
    m_rejections.clear();
    m_removedIds.clear();

    for (const DirResult &slot : batch) {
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

        // 同一 id：清单没变就保留实例状态；变了标记 NeedsRestart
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
                // 进程不再可通信时立刻退订，避免往已关闭的通道写事件
                if (state == PluginState::Stopped || state == PluginState::Crashed
                    || state == PluginState::Failed || state == PluginState::Legacy) {
                    m_bus->unsubscribe(id);
                    m_pingFailures.remove(id);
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
                m_dispatcher->handle(id, method, reqId, params, h->channel(), findById(id));
            });
    connect(host, &ProcessHost::rpcCallFinished, this,
            [this, id](int callId, const QJsonValue &result, int code, const QString &message) {
                onRpcCallFinished(id, callId, result, code, message);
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
    m_bus->unsubscribe(id);
    if (ProcessHost *host = m_hosts.value(id)) host->stop();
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

// ---------------------------------------------------------------------------
// 消息管道（M4）
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// 信任（M4.5）
// ---------------------------------------------------------------------------

void Kernel::setTrustStore(TrustStore *store)
{
    if (!store) return;
    m_trust = store;
    if (m_dispatcher) m_dispatcher->setTrustStore(store);
}

TrustInfo Kernel::trustInfo(const QString &id) const
{
    TrustInfo info;
    const Manifest *m = findByIdPtr(id);
    if (!m || !m_trust) return info;

    const TrustRecord rec = m_trust->record(id);
    info.storedHash = rec.hash;
    info.grants = rec.grants;
    info.currentHash = m->manifestHash;
    return info;
}

void Kernel::trust(const QString &id)
{
    const Manifest *m = findByIdPtr(id);
    if (!m || !m_trust) return;
    trustWithGrants(id, m->permissions);
}

void Kernel::trustWithGrants(const QString &id, const QStringList &grants)
{
    const Manifest *m = findByIdPtr(id);
    if (!m || !m_trust) return;

    TrustRecord rec;
    rec.hash = m->manifestHash;
    // 只记录清单里确实声明的权限（防止 UI/调用方塞入未申请的权限）
    for (const QString &g : grants) {
        if (m->permissions.contains(g) && !rec.grants.contains(g)) rec.grants.append(g);
    }
    const QStringList skipped = [&m, &grants] {
        QStringList out;
        for (const QString &g : m->permissions) {
            if (!grants.contains(g)) out.append(g);
        }
        return out;
    }();
    m_trust->save(id, rec);

    QString line = QStringLiteral("[信任] 已授权 %1/%2 项权限（清单哈希 %3）")
                       .arg(rec.grants.size())
                       .arg(m->permissions.size())
                       .arg(m->manifestHash.left(12));
    if (!skipped.isEmpty()) line += QStringLiteral("；未授权：%1").arg(skipped.join(QStringLiteral(", ")));
    m_log->append(id, line, false);
}

void Kernel::revokeTrust(const QString &id)
{
    if (!m_trust) return;
    m_trust->clear(id);
    m_log->append(id, QStringLiteral("[信任] 已撤销，权限全部失效"), false);
}

bool Kernel::isAuthorized(const QString &id, const QString &permission) const
{
    const Manifest *m = findByIdPtr(id);
    if (!m || !m_trust) return false;
    return m_trust->record(id).grantsPermission(m->manifestHash, permission);
}

void Kernel::runPipeline(Pipeline::Stage stage, const QJsonObject &message, int budgetMs,
                         std::function<void(const Pipeline::Result &)> done)
{
    m_pipeline->run(stage, message, budgetMs, std::move(done));
}

QStringList Kernel::pipelineParticipants(Pipeline::Stage stage) const
{
    const QString stageName = Pipeline::stageName(stage);

    struct Entry
    {
        int priority;
        QString id;
    };
    QList<Entry> entries;

    for (const Manifest &m : m_manifests) {
        bool participates = false;
        int priority = 100;
        for (const PipelineContribution &p : m.pipelines) {
            if (p.stage != stageName) continue;
            participates = true;
            priority = p.priority;
            break;
        }
        if (!participates) continue;

        // 只有已经握手成功（Ready）且通道可用的进程才能响应管道；
        // 握手前 / 失联失败的插件不能占管道预算
        const ProcessHost *host = m_hosts.value(m.id);
        if (!host || host->state() != PluginState::Ready || !host->channel()) continue;

        entries.append({ priority, m.id });
    }

    // 小优先级先执行；同优先级按 id 稳定排序，保证结果可复现
    std::sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
        if (a.priority != b.priority) return a.priority < b.priority;
        return a.id < b.id;
    });

    QStringList out;
    for (const Entry &e : entries) out.append(e.id);
    return out;
}

void Kernel::invokePipelinePlugin(const QString &pluginId, Pipeline::Stage stage,
                                  const QJsonObject &message,
                                  std::function<void(const QJsonObject &)> callback)
{
    ProcessHost *host = m_hosts.value(pluginId);
    if (!host || host->state() != PluginState::Ready || !host->channel()) {
        if (callback) callback(QJsonObject());
        return;
    }

    QJsonObject params;
    params.insert(QStringLiteral("stage"), Pipeline::stageName(stage));
    params.insert(QStringLiteral("message"), message);

    const int callId = host->channel()->call(QString::fromLatin1(methods::kHostPipelineInvoke),
                                             params, kPipelinePluginTimeoutMs);
    const QString key = pluginId + QLatin1Char('#') + QString::number(callId);
    m_calls.insert(key, [callback](bool ok, const QJsonObject &result) {
        if (callback) callback(ok ? result : QJsonObject());
    });
}

void Kernel::pingReadyPlugins()
{
    for (auto it = m_hosts.constBegin(); it != m_hosts.constEnd(); ++it) {
        ProcessHost *host = it.value();
        if (!host || !host->channel()) continue;
        if (host->state() != PluginState::Ready) continue;

        const QString pluginId = it.key();
        const int callId = host->channel()->call(QString::fromLatin1(methods::kHostPing),
                                                 QJsonObject(), kPingTimeoutMs);
        const QString key = pluginId + QLatin1Char('#') + QString::number(callId);

        m_calls.insert(key, [this, pluginId](bool ok, const QJsonObject &) {
            if (ok) {
                m_pingFailures.remove(pluginId);
                return;
            }
            const int fails = m_pingFailures.value(pluginId) + 1;
            m_pingFailures.insert(pluginId, fails);
            if (fails < kPingFailThreshold) {
                m_log->append(pluginId,
                              QStringLiteral("[内核] HostPing 无响应（%1/%2）")
                                  .arg(fails)
                                  .arg(kPingFailThreshold),
                              true);
                return;
            }
            m_pingFailures.remove(pluginId);
            ProcessHost *host = m_hosts.value(pluginId);
            if (host && host->state() == PluginState::Ready) {
                host->terminateUnresponsive();
            }
        });
    }
}

void Kernel::onRpcCallFinished(const QString &pluginId, int callId, const QJsonValue &result,
                               int code, const QString &message)
{
    const QString key = pluginId + QLatin1Char('#') + QString::number(callId);
    const auto it = m_calls.find(key);
    if (it == m_calls.end()) return;

    auto callback = it.value();
    m_calls.erase(it);

    const bool ok = (code == 0);
    if (!ok) {
        m_log->append(pluginId,
                      QStringLiteral("[内核] 请求失败（%1），按 pass 放行").arg(message), true);
    }

    callback(ok, ok ? result.toObject() : QJsonObject());
}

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
