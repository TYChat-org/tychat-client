#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include "xpr/HostCallbacks.h"
#include "xpr/Manifest.h"
#include "xpr/Pipeline.h"
#include "xpr/PluginState.h"
#include "xpr/TrustStore.h"

namespace xpr {
class Kernel;
}

namespace tychat {

/**
 * 插件声明的菜单项。
 *
 * action 取值：
 *   launch   启动插件的 entry（默认）
 *   stop     停止插件进程（受管插件）
 *   restart  重启插件进程（受管插件）
 *   status   弹出运行状态（状态、pid、最近日志）
 *   open     用系统默认程序打开 target（支持 %APPDATA% 等变量）
 *   url      用浏览器打开 target
 *   message  弹出提示框，target 是文本内容
 */
struct PluginMenuItem
{
    QString label;
    QString action = QStringLiteral("launch");
    QString target;
    QString slot = QStringLiteral("MenuServices"); // 贡献槽位：MenuServices / ChatComposerToolbar 等
};

/**
 * 插件声明的侧栏面板（HTML）。
 */
struct PluginPanel
{
    QString id;        // 面板 id（来自清单 contributes.panels[].id）
    QString title;
    QString file;      // 相对插件目录的 html 文件（type=html 时）
    QString absPath;   // 解析后的绝对路径
    QString type = QStringLiteral("html");  // 渲染器名：html / kv / builtin.manager
    bool valid = false;
};

/**
 * 一个插件的元信息（兼容视图）。
 *
 * 由 xpr::Manifest 投影而来，只保留 M0 之前 UI 代码会读到的字段。
 * 新代码请直接使用 xpr::Manifest —— 本结构随门面一起在 M5 移除。
 */
struct PluginInfo
{
    QString id;
    QString name;
    QString version;
    QString type;        // server / tool / builtin（v1 语义，由 capabilities 反推）
    QString entry;       // 相对插件目录的可执行文件
    QString description;
    QString author;
    QString dir;         // 插件目录绝对路径
    bool valid = false;
    bool builtin = false; // 内置：无独立进程，由主程序渲染

    /**
     * 独立顶级菜单标题。
     *
     * 非空时 menuItems 不再挂到「服务」菜单，而是单独组成一个以该标题命名的
     * 顶级菜单（如 "服务端"）。空字符串表示沿用旧行为。
     */
    QString menuTitle;

    /**
     * 状态文件（已展开变量的绝对路径）。
     *
     * 插件运行时写入 JSON 状态（端口、邀请码、pid…），主程序「运行状态」动作
     * 读取它并展示。空字符串表示插件不提供。
     */
    QString statusFile;

    /** 清单声明的权限（信任确认框要展示给用户；声明 ≠ 授权） */
    QStringList permissions;

    /** 清单的配置 schema（contributes.configuration）；空 = 无自动设置页 */
    QList<xpr::ConfigField> configFields;
    QList<xpr::ThemeContribution> themes; // contributes.themes（纯配色数据）

    QList<PluginMenuItem> menuItems;
    PluginPanel panel;
};

/**
 * 【兼容门面】v1 的插件入口，内部完全委托 xpr::Kernel。
 *
 * 存在意义：让 MainWindow / PluginManagerPanel / 测试在 M0 期间不用改动，
 * 从而保证「重构前后行为一致」。真实逻辑在 xpr/ 下：
 *   扫描 → 解析 → 校验 → 兼容映射 见 xpr::Kernel + ManifestValidator。
 *
 * 历史上规划的「M5 删除门面」未执行；当前仍作为 UI 与内核之间的稳定门面。
 */
class PluginManager : public QObject
{
    Q_OBJECT

public:
    explicit PluginManager(QObject *parent = nullptr);

    /**
     * 扫描插件目录。
     * @param appDir 主程序所在目录（ExPlugin 在其下）
     * @returns 扫描到的合法插件数
     */
    int scan(const QString &appDir);

    /**
     * 异步扫描：立即返回，后台线程池并行校验插件目录。
     * 完成后发 scanFinished，此时 plugins() 已是最新结果。
     */
    void scanAsync(const QString &appDir);

    bool isScanning() const;

    QList<PluginInfo> plugins() const { return m_view; }
    int count() const;

    bool hasType(const QString &type) const;
    PluginInfo findFirst(const QString &type) const;

    /** 按插件 id 查找（运行控制与状态栏用）；找不到返回 valid == false 的空对象 */
    PluginInfo findById(const QString &id) const;

    /** 插件目录是否存在（用于提示用户） */
    static bool pluginDirExists(const QString &appDir);

    /** ExPlugin 目录的绝对路径 */
    static QString pluginDirOf(const QString &appDir);

    /**
     * 启动插件进程。
     *
     * 语义（M0.5 起）：**返回 true 只表示「已提交启动请求」**，不代表插件已 Ready，
     * 它可能在几百毫秒后 Crashed。真正的结果请订阅 pluginStateChanged。
     *
     * @param info 插件信息
     * @param error 失败时写入错误描述
     */
    bool launch(const PluginInfo &info, QString *error = nullptr);

    // ---- 运行期控制（M0.5）----
    void stop(const QString &id);
    bool restart(const QString &id, QString *error = nullptr);
    bool isRunning(const QString &id) const;
    xpr::PluginState stateOf(const QString &id) const;
    qint64 pidOf(const QString &id) const;
    QStringList logOf(const QString &id) const;

    /** 客户端权限调用审计 JSON（成功/被拒的受权限保护方法，最近 500 条） */
    QJsonArray auditJson() const;
    /** 审计落盘文件（JSONL；空 = 仅内存；设置时加载历史） */
    void setAuditFilePath(const QString &path);
    /** TYCHAT_XPR=0 时为 true：不扫描/不加载任何插件（scan/scanAsync/setDevDirs 直接跳过） */
    bool isDisabled() const { return m_disabled; }
    /** 各插件进程资源峰值（Windows Job Object：peakJobMemoryBytes / peakProcessMemoryBytes） */
    QJsonObject resourceReport() const;

    /** 展开 %APPDATA%、%LOCALAPPDATA%、%PROGRAMFILES%、%USERPROFILE% 等变量 */
    static QString expandPath(const QString &path);

    // ---- 事件与 RPC（M2）----

    /**
     * 注入主程序业务能力。必须在启动任何插件之前调用，
     * 否则插件调用 chat.* / conv.list 会返回 -32004。
     */
    void setHostCallbacks(const xpr::HostCallbacks &callbacks);

    /** 发布事件；只有订阅了该主题且已握手的插件会收到 */
    void publish(const QString &topic, const QJsonObject &payload);

    /** 发布粘性事件：晚于事件握手订阅的插件补收一次（AppReady 用） */
    void publishSticky(const QString &topic, const QJsonObject &payload);

    /** 插件通过 UiPanelUpdate 推送的面板数据（key: 插件 id + 面板 id） */
    QJsonObject panelData(const QString &pluginId, const QString &panelId) const;

    /** 宿主→插件 UI 动作（HostUiAction）；插件未就绪返回 false（不回调） */
    bool invokeUiAction(const QString &pluginId, const QString &slot, const QString &actionId,
                        const QJsonObject &context = QJsonObject(),
                        std::function<void(bool, const QJsonObject &)> done = nullptr);

    /** 面板首次可见时向插件要数据（HostPanelPull）；插件未就绪返回 false（不回调） */
    bool pullPanel(const QString &pluginId, const QString &panelId,
                   std::function<void(bool, const QJsonObject &)> done = nullptr);

    /** 当前可用斜杠命令（已授权、去重、按 name 排序） */
    QList<xpr::CommandInfo> commands() const;

    /** 调插件执行斜杠命令（HostCommandInvoke）；未注册/未授权/未就绪返回 false（不回调） */
    bool invokeCommand(const QString &pluginId, const QString &command, const QString &args,
                       const QString &conversationId,
                       std::function<void(bool, const QJsonObject &)> done = nullptr);

    /** 指定槽位的菜单项贡献（如 "ChatComposerToolbar"）；空 slot 视为 MenuServices */
    QList<QPair<PluginInfo, PluginMenuItem>> slotItems(const QString &slot) const;

    /** 当前可用的消息右键动作（contributes.messageActions，已授权、全局去重） */
    QList<xpr::MessageActionInfo> messageActions() const;
    /** 调插件执行消息右键动作（HostMessageAction）；未声明/未授权/未就绪返回 false（不回调） */
    bool invokeMessageAction(const QString &pluginId, const QString &action, const QJsonObject &message,
                             std::function<void(bool ok, const QJsonObject &result)> done = nullptr);

    /** 调插件处理交互式卡片（HostCardAction）；插件未就绪/未运行返回 false（不回调） */
    bool invokeCardAction(const QString &pluginId, const QString &action, const QString &messageId,
                          const QString &conversationId, const QJsonObject &values = QJsonObject(),
                          std::function<void(bool ok, const QJsonObject &result)> done = nullptr);

    /** 开发者模式：直接加载未打包的插件目录（--plugin-dev-dir） */
    void setDevDirs(const QStringList &dirs);
    /** 开发者模式：RPC 追踪开关（[trace] 日志） */
    void setTraceEnabled(bool enabled);

    /**
     * 执行一段消息管道（M4）。
     * @param budgetMs 总预算；到期按 pass 放行
     * @param done 回调里给出 action（pass/drop/replace）、最终 message 与超时标记
     */
    void runPipeline(xpr::Pipeline::Stage stage, const QJsonObject &message, int budgetMs,
                     std::function<void(const QJsonObject &result)> done);

    bool pipelineBusy() const;

    // ---- 信任（M4.5）----

    /** 当前清单与用户上次确认的哈希是否一致 */
    xpr::TrustInfo trustInfo(const QString &id) const;

    /** 记录「当前清单已被信任」 */
    void trust(const QString &id);

    /** 只授予 grants 中的权限（逐项勾选 / 修改授权） */
    void trustWithGrants(const QString &id, const QStringList &grants);

    void revokeTrust(const QString &id);

signals:
    void scanned(int validCount);

    /** 异步扫描开始 / 结束 */
    void scanStarted();
    void scanFinished(int validCount);

    /** 插件实例状态变化（Starting / Ready / Legacy / Crashed / Failed …） */
    void pluginStateChanged(const QString &id, xpr::PluginState state, const QString &detail);
    void pluginLogAppended(const QString &id, const QString &line, bool isError);

    /** 插件推送了面板数据（kv 渲染器据此刷新） */
    void pluginPanelUpdated(const QString &pluginId, const QJsonObject &payload);

private:
    /** 把内核的清单重新投影到 v1 视图 */
    void syncView();

    xpr::Kernel *m_kernel = nullptr;
    bool m_disabled = false; // TYCHAT_XPR=0：插件系统总开关（不扫描/不加载）
    QList<PluginInfo> m_view;
};

} // namespace tychat
