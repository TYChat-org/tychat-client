#pragma once

#include <QHash>
#include <QSet>
#include <QJsonObject>
#include "xpr/AuditLog.h"
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <memory>

#include "xpr/HostCallbacks.h"
#include "xpr/Manifest.h"
#include "xpr/Pipeline.h"
#include "xpr/PluginScanner.h"
#include "xpr/TrustStore.h"

class QThreadPool;
class QTimer;

class QTimer;

namespace xpr {

class EventBus;
class ProcessHost;
class RpcChannel;
class PluginLog;
class RpcDispatcher;
class HealthMonitor;
class PipelineService;
class TrustGate;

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
    bool isScanning() const { return m_scanner && m_scanner->isScanning(); }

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

    // ---- 宿主→插件 UI 请求（M3.5）----

    /**
     * 用户触发面板动作：向插件发 HostUiAction 请求（params {slot, actionId, context?}）。
     * 插件未就绪/无通道返回 false 且不回调；已发出则通过 done 回包（超时按失败回调）。
     */
    bool invokeUiAction(const QString &pluginId, const QString &slot, const QString &actionId,
                        const QJsonObject &context,
                        std::function<void(bool ok, const QJsonObject &result)> done = nullptr);

    /**
     * 面板首次可见：向插件发 HostPanelPull 请求（params {panelId}）；
     * 插件随后用 UiPanelUpdate 推送数据。未就绪返回 false 且不回调。
     */
    bool pullPanel(const QString &pluginId, const QString &panelId,
                   std::function<void(bool ok, const QJsonObject &result)> done = nullptr);

    // ---- 斜杠命令（contributes.commands）----

    /**
     * 当前可用命令：插件清单有效；命令声明了 permission 的须已被信任并授予该权限；
     * 跨插件重名时扫描顺序先者生效；结果按 name 排序（供输入框 `/` 补全）。
     */
    QList<CommandInfo> commands() const;

    // ---- 开发者模式（P1 §3.4）----

    /** 直接加载未打包的插件目录（目录本身含 plugin.json，或直接子目录含 plugin.json） */
    void setDevDirs(const QStringList &dirs);

    /** 追踪开关：把 RPC 往返写入插件日志（前缀 [trace]）；环境变量 XPR_TRACE=1 也会开启 */
    void setTraceEnabled(bool enabled);
    bool traceEnabled() const { return m_trace; }

    /**
     * 调插件执行命令：发 HostCommandInvoke {command, args, conversationId?}（超时 5 s）。
     * 未注册 / 未授权 / 插件未 Ready 时返回 false 且不回调。
     */
    bool invokeCommand(const QString &pluginId, const QString &command, const QString &args,
                       const QString &conversationId,
                       std::function<void(bool ok, const QJsonObject &result)> done = nullptr);

    // ---- 消息右键动作（P2 §4.2）----

    /** 当前可用的消息动作（已授权、全局 id 去重、按扫描顺序） */
    QList<MessageActionInfo> messageActions() const;

    /**
     * 调插件执行消息右键动作：发 HostMessageAction {action, message}（超时 5 s）。
     * 未声明 / 未授权 / 插件未 Ready 时返回 false 且不回调。
     */
    bool invokeMessageAction(const QString &pluginId, const QString &action, const QJsonObject &message,
                             std::function<void(bool ok, const QJsonObject &result)> done = nullptr);

    // ---- 交互式卡片（P2 §4.1）----

    /**
     * 调插件处理卡片交互（按钮/表单提交）：发 HostCardAction {action, messageId, conversationId, values?}
     * （超时 5 s）。插件未就绪/未运行返回 false 且不回调。
     */
    bool invokeCardAction(const QString &pluginId, const QString &action, const QString &messageId,
                          const QString &conversationId, const QJsonObject &values = QJsonObject(),
                          std::function<void(bool ok, const QJsonObject &result)> done = nullptr);

    // ---- 插件间能力调用（capabilities + HostCapability*）----

    /**
     * 生效的能力提供者表：清单 `capabilities` 声明即注册；同名能力按扫描顺序先者生效
     * （后到者冲突忽略）。结果按清单顺序。
     */
    QList<CapabilityInfo> capabilityProviders() const;

    // ---- 消息管道（M4）----

    /**
     * 执行一段消息管道。
     * @param budgetMs 总预算，到期按 pass 放行（绝不阻塞发送）
     */
    void runPipeline(Pipeline::Stage stage, const QJsonObject &message, int budgetMs,
                     std::function<void(const Pipeline::Result &)> done);

    bool pipelineBusy() const;

    Pipeline *pipeline() const;

    // ---- 信任（M4.5）----

    /** 注入信任存储（不接管所有权）；默认用 QSettings */
    void setTrustStore(TrustStore *store);

    /** 当前插件内容指纹与用户上次确认的是否一致 */
    TrustInfo trustInfo(const QString &id) const;

    /** 权限调用审计（成功/被拒的受权限保护方法，最近 500 条） */
    const AuditLog &auditLog() const { return m_audit; }
    /** 审计落盘文件（JSONL，超限轮转 .1/.2；空 = 仅内存；设置时加载历史） */
    void setAuditFilePath(const QString &path) { m_audit.setFilePath(path); }
    /** 各插件进程资源峰值（Windows Job Object；无进程/非 Windows 为空对象） */
    QJsonObject resourceReport() const;

    /** 记录「当前插件内容已被信任」，并把清单声明的全部权限写入授权列表（旧行为/兼容） */
    void trust(const QString &id);

    /**
     * 记录「当前插件内容已被信任」，但只授予 grants 中列出的权限。
     * 用于确认框的逐项勾选：未勾选的权限不会被授予（可传空列表 = 只信任不授权）。
     */
    void trustWithGrants(const QString &id, const QStringList &grants);

    /** 撤销信任（下次启动会重新弹确认框） */
    void revokeTrust(const QString &id);

    /**
     * 该插件的某项权限是否已被用户授予。
     * 判定链：内容指纹一致（已信任） && 授权列表包含该权限。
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

private:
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

    /** 对一批目录结果做对账、去重、状态写回与环检测 —— 同步/异步的唯一合并入口 */
    void applyResults(const QVector<ScanItem> &slots);

    /** 处理插件发来的 HostCapabilityList / HostCapabilityCall 请求 */
    void handleCapabilityRpc(const QString &pluginId, const QString &method, const QJsonValue &id,
                             const QJsonObject &params, RpcChannel *channel);

    /** 开发者模式：1 s 轮询 dev 插件目录指纹；变化则重扫，正在运行的 dev 插件自动重启 */
    void pollDevPlugins();

    /** 依赖级联：插件 id 离开 Ready/停止后，停掉 requires.plugins 引用它的插件 */
    void cascadeStopDependents(const QString &id);

    QList<Manifest> m_manifests;
    QList<Rejection> m_rejections;
    QStringList m_removedIds;
    QHash<QString, ProcessHost *> m_hosts;
    PluginLog *m_log = nullptr;
    AuditLog m_audit;

    // ---- 事件上报（M2）----
    EventBus *m_bus = nullptr;
    RpcDispatcher *m_dispatcher = nullptr;
    HostCallbacks m_callbacks;

    /** key = pluginId + "/" + panelId */
    QHash<QString, QJsonObject> m_panelData;

    /** restart() 请求：等进程优雅停止后自动重新 start */
    QSet<QString> m_restartAfterStop;

    // ---- 从 Kernel 拆出的服务（保持公共接口不变）----
    PluginScanner *m_scanner = nullptr;                 // 目录扫描/异步任务
    std::unique_ptr<TrustGate> m_trustGate;             // 信任存储与权限判定
    std::unique_ptr<PipelineService> m_pipelineService; // 管道与待回包调用表
    HealthMonitor *m_health = nullptr;                  // HostPing 存活监控

    // ---- 开发者模式 ----
    QTimer *m_devTimer = nullptr;
    QHash<QString, QString> m_devLastHash; // dev 插件目录 → 上次内容指纹
    bool m_trace = false;                  // RPC 追踪开关
};

} // namespace xpr
