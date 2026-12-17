#pragma once

#include <QHash>
#include <QSet>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

#include "xpr/HostCallbacks.h"
#include "xpr/Manifest.h"
#include "xpr/Pipeline.h"
#include "xpr/TrustStore.h"

class QThreadPool;
class QTimer;

namespace xpr {

class EventBus;
class ProcessHost;
class PluginLog;
class RpcDispatcher;

/**
 * 插件内核（XPR）。
 *
 * 职责分两层：
 *   1. **事实层**：扫描 ExPlugin/ → 校验清单 → 登记合法插件 → 记录拒绝原因。
 *   2. **运行层**（M0.5 起）：受管进程、状态机、日志、启停。
 *
 * 内核不认识任何业务概念（会话、消息、未读…），只认识插件与进程。
 * 事件总线、RPC 方法、槽位、权限在 M2/M3 接入。
 *
 * 写操作边界：Kernel 只读文件系统；安装/删除/备份由 ExPluginManager 负责。
 * 唯一的写是 QSettings 里的启用与信任记录（M4）。
 */
class Kernel : public QObject
{
    Q_OBJECT

public:
    /** 一个被拒绝的插件目录：目录绝对路径 + 拒绝原因。 */
    struct Rejection
    {
        QString dir;
        QString reason;
    };

    explicit Kernel(QObject *parent = nullptr);
    ~Kernel() override;

    /**
     * 扫描插件目录（只读 + 增量对账）。
     *
     * 同一 id 再次扫描时：
     *   - 清单未变 → 保留实例与运行状态（不会击落正在跑的进程）
     *   - 清单变化 → 标记 NeedsRestart
     *   - 目录消失 → 记入 removedIds()，并停止对应进程
     *
     * @returns 合法插件数
     */
    int scan(const QString &appDir);

    /**
     * 异步扫描：立即返回，在后台线程池里并行校验各插件目录，
     * 全部完成后回到主线程合并结果并发出 scanFinished。
     *
     * 合并逻辑（对账、去重、环检测）与同步 scan() 完全共用。
     * 重复调用时只有最后一次的结果会被采纳（generation 校验）。
     */
    void scanAsync(const QString &appDir);

    /** 是否有异步扫描正在进行 */
    bool isScanning() const { return m_scanning; }

    QList<Manifest> manifests() const { return m_manifests; }
    int count() const { return int(m_manifests.size()); }

    bool hasCapability(const QString &capability) const;
    QList<Manifest> withLegacyType(const QString &type) const;
    Manifest findById(const QString &id) const;

    QList<Rejection> rejections() const { return m_rejections; }
    QStringList removedIds() const { return m_removedIds; }

    // ---- 运行期 ----
    /** 启动插件；true 只表示「启动成功」，不代表已 Ready（可能稍后 Crashed） */
    bool start(const QString &id, QString *error = nullptr);
    bool startByDir(const QString &dir, QString *error = nullptr);

    /** 优雅停止：HostShutdown → terminate → kill */
    void stop(const QString &id);

    /** 立即杀死后重新启动 */
    bool restart(const QString &id, QString *error = nullptr);

    bool isRunning(const QString &id) const;
    PluginState stateOf(const QString &id) const;
    qint64 pidOf(const QString &id) const;

    QStringList logLines(const QString &id) const;

    /** 停止所有进程（析构与退出时调用） */
    void stopAll();

    // ---- 事件与 RPC（M2）----

    /**
     * 注入主程序提供的业务能力（发消息、会话列表、通知…）。
     * 内核自身不认识这些概念，只做转发与权限记账。
     */
    void setHostCallbacks(const HostCallbacks &callbacks);

    /** 发布一条事件；只有订阅了该主题的插件会收到 */
    void publish(const QString &topic, const QJsonObject &payload);

    /** 发布粘性事件：记住最新值，之后才握手订阅的插件补收一次（AppReady 用） */
    void publishSticky(const QString &topic, const QJsonObject &payload);

    EventBus *eventBus() const { return m_bus; }

    /** 插件通过 UiPanelUpdate 推送的面板数据；无数据时返回空对象 */
    QJsonObject panelData(const QString &pluginId, const QString &panelId) const;

    // ---- 消息管道（M4）----

    /**
     * 执行一段消息管道。
     * @param budgetMs 总预算，到期按 pass 放行（绝不阻塞发送）
     */
    void runPipeline(Pipeline::Stage stage, const QJsonObject &message, int budgetMs,
                     std::function<void(const Pipeline::Result &)> done);

    bool pipelineBusy() const { return m_pipeline && m_pipeline->isBusy(); }

    Pipeline *pipeline() const { return m_pipeline; }

    // ---- 信任（M4.5）----

    /** 注入信任存储（不接管所有权）；默认用 QSettings */
    void setTrustStore(TrustStore *store);

    /** 当前清单与用户上次确认的哈希是否一致 */
    TrustInfo trustInfo(const QString &id) const;

    /** 记录「当前清单已被信任」，并把清单声明的全部权限写入授权列表（旧行为/兼容） */
    void trust(const QString &id);

    /**
     * 记录「当前清单已被信任」，但只授予 grants 中列出的权限。
     * 用于确认框的逐项勾选：未勾选的权限不会被授予（可传空列表 = 只信任不授权）。
     */
    void trustWithGrants(const QString &id, const QStringList &grants);

    /** 撤销信任（下次启动会重新弹确认框） */
    void revokeTrust(const QString &id);

    /**
     * 该插件的某项权限是否已被用户授予。
     * 判定链：清单哈希一致（已信任） && 授权列表包含该权限。
     */
    bool isAuthorized(const QString &id, const QString &permission) const;

    PluginLog *log() const { return m_log; }

    static QString pluginDirOf(const QString &appDir);
    static bool pluginDirExists(const QString &appDir);
    static QString expandPath(const QString &path);

signals:
    void scanned(int validCount);
    void manifestRejected(const QString &dir, const QString &reason);

    /** 异步扫描开始 / 结束（同步 scan() 不发 scanStarted） */
    void scanStarted();
    void scanFinished(int validCount);

    /** 插件实例状态变化（Starting / Ready / Legacy / Crashed / Failed …） */
    void pluginStateChanged(const QString &id, xpr::PluginState state, const QString &detail);
    void pluginLogAppended(const QString &id, const QString &line, bool isError);
    void pluginHandshaked(const QString &id, const QJsonObject &hello);

    /** 插件通过 UiPanelUpdate 推送的面板数据（M3 渲染器消费） */
    void panelUpdated(const QString &pluginId, const QJsonObject &payload);

public:
    /**
     * 内部接口：后台扫描任务回填单个目录的结果。
     * 只允许由 DirScanTask 在**主线程**通过队列调用。
     */
    void onDirScanned(int generation, int index, Manifest manifest, const QString &reason);

private:
    /** 单个插件目录的扫描结果（同步与异步共用） */
    struct DirResult
    {
        QString dir;
        Manifest manifest;
        QString reason;
        bool ready = false;
    };

    const Manifest *findByIdPtr(const QString &id) const;
    void rejectDependencyCycles();
    void handlePluginNotification(const QString &id, const QString &method, const QJsonObject &params);
    void updateState(const QString &id, PluginState state);

    /** 握手完成：订阅事件、下发 HostWelcome */
    void onHandshake(const QString &id, const QJsonObject &hello);

    /** 把总线事件编码成 HostEvent 写入插件通道 */
    void deliverEvent(const QString &pluginId, const QString &topic, const QJsonObject &payload);

    /** UiPanelUpdate 落地：存数据 + 转发信号 */
    void onPanelUpdated(const QString &pluginId, const QJsonObject &payload);

    /** 该阶段按 priority 排好序的参与插件 */
    QStringList pipelineParticipants(Pipeline::Stage stage) const;

    /** 向单个插件发起管道请求 */
    void invokePipelinePlugin(const QString &pluginId, Pipeline::Stage stage,
                              const QJsonObject &message,
                              std::function<void(const QJsonObject &)> callback);

    /** 内核发起的请求有了结果：查表回调 */
    void onRpcCallFinished(const QString &pluginId, int callId, const QJsonValue &result,
                           int code, const QString &message);

    /** 对已握手的插件发存活检查（HostPing） */
    void pingReadyPlugins();

    /** 枚举 ExPlugin 下的候选插件目录（主线程，只做目录列举） */
    static QList<QString> enumeratePluginDirs(const QString &appDir);

    /** 对一批目录结果做对账、去重、状态写回与环检测 —— 同步/异步的唯一合并入口 */
    void applyResults(const QVector<DirResult> &slots);

    void finishAsyncScan(int generation);

    QList<Manifest> m_manifests;
    QList<Rejection> m_rejections;
    QStringList m_removedIds;
    QHash<QString, ProcessHost *> m_hosts;
    PluginLog *m_log = nullptr;

    // ---- 事件上报（M2）----
    EventBus *m_bus = nullptr;
    RpcDispatcher *m_dispatcher = nullptr;
    HostCallbacks m_callbacks;

    /** key = pluginId + "/" + panelId */
    QHash<QString, QJsonObject> m_panelData;

    // ---- 消息管道（M4）----
    Pipeline *m_pipeline = nullptr;
    /** key = pluginId + "#" + callId；ok 表示插件是否正常回包 */
    QHash<QString, std::function<void(bool, const QJsonObject &)>> m_calls;
    QTimer *m_pingTimer = nullptr;

    /** HostPing 连续失败计数（达到阈值判定失联并触发重启/熔断） */
    QHash<QString, int> m_pingFailures;

    /** restart() 请求：等进程优雅停止后自动重新 start */
    QSet<QString> m_restartAfterStop;

    // ---- 信任（M4.5）----
    TrustStore *m_trust = nullptr;        // 当前使用的存储（可能是注入的）
    TrustStore *m_ownedTrust = nullptr;   // 默认实现，析构时释放

    // ---- 异步扫描状态 ----
    QThreadPool *m_pool = nullptr;
    int m_scanGeneration = 0;
    int m_pendingScanCount = 0;
    bool m_scanning = false;
    QVector<DirResult> m_scanSlots;
};

} // namespace xpr
