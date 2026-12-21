#pragma once

#include <QHash>
#include <QJsonValue>

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include "plugin-api.h" // shared/plugin-api.h：契约常量唯一出处
#include "xpr/PluginState.h"

namespace xpr {

/**
 * 插件契约版本（XPR_API）在 shared/plugin-api.h 里定义，
 * 这里只做转发，避免常量出现两份。
 */

/** 插件运行形态。 */
enum class RuntimeType
{
    Process,    // 独立子进程，通过 NDJSON/JSON-RPC 与内核通信
    InProcess,  // 内置：没有独立进程，界面由内核渲染
};

/**
 * 进程型插件的 stdio 策略。
 *
 * 默认 Inherit：stdin/stdout 直连控制台，等价 v1 的 startDetached 行为，
 *               存量插件（如交互式收集配置的 Hub 启动器）零改动可用。
 * Rpc：        内核接管 stdin/stdout 作为 NDJSON 通道，插件必须实现 --host-bridge。
 *               M0 尚未实现受管进程，声明 Rpc 的插件会被拒绝启动。
 */
enum class StdioMode
{
    Inherit,
    Rpc,
};

/** 插件配置字段 schema（contributes.configuration.fields[]）：宿主据此自动生成设置页 */
struct ConfigField
{
    QString key;          // 也是 HostConfigGet/Set 的 key
    QString title;        // 显示名（缺省用 key）
    QString type;         // string | text | int | bool | enum
    QString description;
    bool secret = false;  // true：QSettings 中用 DPAPI 加密保存，get 时解密返回插件
    bool hasDefault = false;
    QJsonValue defaultValue;
    QStringList options;  // enum 可选项
};

/** 插件声明的斜杠命令（contributes.commands[]） */
struct CommandContribution
{
    QString name;         // 不含 /；[a-z][a-z0-9_-]{0,31}
    QString description;  // 展示用（≤120）
    QString argsHint;     // 展示用（≤40）
    QString permission;   // 可选：调用该命令需要的权限（必须已被信任授予）
};

/** 可用命令的投影（Kernel::commands()）：name 全局唯一（扫描顺序先者生效） */
struct CommandInfo
{
    QString name;
    QString description;
    QString argsHint;
    QString permission;
    QString pluginId;
};

/** 插件声明的消息右键动作（contributes.messageActions[]） */
struct MessageActionContribution
{
    QString id;          // [a-z][a-z0-9_-]{0,31}
    QString title;       // 菜单显示文字（≤60；缺省 id）
    QString permission;  // 可选：调用需要的权限
};

/** 插件声明的主题（contributes.themes[]）：base 决定深/浅基底，colors 为字段名 → "#rrggbb" 覆盖 */
struct ThemeContribution
{
    QString id;                         // [a-z][a-z0-9_-]{0,31}
    QString name;                       // ≤40，缺省 id
    QString base = QStringLiteral("dark"); // light / dark
    QHash<QString, QString> colors;     // 仅 ThemeColors 已知字段；已校验 #rrggbb
};

/** 可用消息动作的投影（Kernel::messageActions()）：id 全局唯一（先扫描到者生效） */
struct MessageActionInfo
{
    QString id;
    QString title;
    QString permission;
    QString pluginId;
};

/** 生效的能力提供者（Kernel::capabilityProviders()）：name 全局唯一（扫描顺序先者生效） */
struct CapabilityInfo
{
    QString name;
    QString pluginId;
};

/** 插件往菜单槽位里加的一项。 */
struct MenuContribution
{
    QString id;
    QString slot = QStringLiteral("MenuServices");
    QString label;
    QString action = QStringLiteral("launch");
    QString target;
};

/** 插件往标签页槽位里加的一个面板。 */
struct PanelContribution
{
    QString id;
    QString slot = QStringLiteral("TabsRight");
    QString title;
    QString renderer = QStringLiteral("html"); // html / kv / builtin.manager / log
    QString file;                               // renderer=html 时相对插件目录
    QString absPath;                            // 解析后的绝对路径
    bool valid = false;
};

/** 插件声明要插入消息流的一段中间件。 */
struct PipelineContribution
{
    QString stage; // inbound / outbound
    int priority = 100;
};

/**
 * 清单的原始（未校验）形态。
 *
 * 只保存从 JSON 直接读出的字段，不含任何派生或校验结果；
 * 校验与 v1→v2 兼容映射在 ManifestValidator 里完成。
 */
struct Manifest
{
    // ---- 身份 ----
    int apiVersion = kApiVersion;
    bool legacy = false; // 清单里没有 apiVersion 字段，按 v1 处理
    QString id;
    QString name;
    QString version;
    QString description;
    QString author;
    QString dir; // 插件目录绝对路径

    /**
     * 插件目录内容指纹（sha256：目录内除隐藏文件与根 settings/ 外的全部文件的
     * 相对路径 + 内容；由 validatePluginDir 计算）。
     * 用于信任判定与增量对账：代码/脚本或清单任一变化都会使指纹变化，
     * 从而标记 NeedsRestart 并要求用户重新确认信任。
     */
    QString manifestHash;

    // ---- 运行时 ----
    bool hasRuntime = false; // 清单里是否显式写了 runtime 对象（v2 才要求）
    RuntimeType runtimeType = RuntimeType::Process;
    StdioMode stdio = StdioMode::Inherit; // 默认不桥接，保证存量插件可启动
    QString entry;      // 相对插件目录的可执行文件
    QStringList args;   // 启动参数
    int readyTimeoutMs = 5000;

    // 崩溃后的自动重启策略：窗口期内最多 maxAttempts 次，超限熔断为 Failed
    int restartMaxAttempts = 3;
    int restartWindowMs = 60000;

    // ---- 依赖 ----
    int hostApi = kApiVersion;
    QStringList requiresPlugins;

    // ---- 声明 ----
    /**
     * 独立顶级菜单标题。
     *
     * 非空时，本插件的 menus[] 不再挂在「服务」菜单下，而是单独组成一个
     * 以该字符串命名的顶级菜单（例："服务端"）。为空表示沿用 v1 行为。
     */
    QString menuTitle;
    /**
     * 状态文件（可选，可用 %APPDATA% 等变量）。
     *
     * 插件运行时把当前状态写成 JSON（端口、邀请码、pid 等），主程序「运行状态」
     * 动作会读它并展示，插件不必实现任何 UI 代码。
     */
    QString statusFile;
    QStringList capabilities;
    /** 清单里**显式声明**的能力（顶层 capabilities + contributes.capabilities）；
     *  legacy type 自动派生的能力（ServiceServer/tool/builtin）只进 capabilities，
     *  不进这里 —— 插件间能力调用只认显式声明。 */
    QStringList declaredCapabilities;
    QStringList permissions;
    QStringList subscriptions;
    QList<MenuContribution> menus;
    QList<PanelContribution> panels;
    QList<PipelineContribution> pipelines;
    /** 配置 schema；空 = 无设置页 */
    QList<ConfigField> configFields;
    /** 斜杠命令声明（contributes.commands） */
    QList<CommandContribution> commands;
    QList<MessageActionContribution> messageActions;
    QList<ThemeContribution> themes;

    // ---- 兼容层派生字段 ----
    // 由 v1 的 type 字段（server/tool/builtin）反推而来，仅供 PluginManager 门面投影，
    // 门面删除后即可移除。内核自身不得依赖此字段做任何判断。
    QString legacyType;

    // ---- 校验结果 ----
    PluginState state = PluginState::Discovered;
    QString error; // 失败原因（供面板显示）
    bool valid = false;

    bool isProcess() const { return runtimeType == RuntimeType::Process; }
};

// ---------------------------------------------------------------------------
// 解析入口（只解析，不校验、不做兼容映射）
// ---------------------------------------------------------------------------

/** 从已解析的 JSON 对象构建清单（v2 字段优先，v1 遗留字段作为回落）。 */
Manifest parseManifestJson(const QJsonObject &object, const QString &pluginDir);

/**
 * 读取并解析 plugin.json。
 * 读取失败或 JSON 非法时返回 valid == false 的空清单，并把原因写入 error。
 */
Manifest loadManifestFile(const QString &pluginDir, const QString &jsonPath,
                          QString *error = nullptr);

/** 插件目录内容指纹（清单 + 除隐藏文件与根 settings/ 外的全部文件，含代码/脚本） */
QString pluginContentFingerprint(const QString &pluginDir);

} // namespace xpr
