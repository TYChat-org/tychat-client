#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include "xpr/PluginState.h"

namespace xpr {
class Kernel;
}

namespace tychat {

/**
 * 插件声明的菜单项。
 *
 * action 取值：
 *   launch   启动插件的 entry（默认）
 *   open     用系统默认程序打开 target（支持 %APPDATA% 等变量）
 *   url      用浏览器打开 target
 *   message  弹出提示框，target 是文本内容
 */
struct PluginMenuItem
{
    QString label;
    QString action = QStringLiteral("launch");
    QString target;
};

/**
 * 插件声明的侧栏面板（HTML）。
 */
struct PluginPanel
{
    QString title;
    QString file;      // 相对插件目录的 html 文件（type=html 时）
    QString absPath;   // 解析后的绝对路径
    QString type = QStringLiteral("html");  // html / plugin-manager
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
 * 门面会随迁移逐阶段收缩，M5 删除。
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

    /** 展开 %APPDATA%、%LOCALAPPDATA%、%PROGRAMFILES%、%USERPROFILE% 等变量 */
    static QString expandPath(const QString &path);

signals:
    void scanned(int validCount);

    /** 插件实例状态变化（Starting / Ready / Legacy / Crashed / Failed …） */
    void pluginStateChanged(const QString &id, xpr::PluginState state, const QString &detail);
    void pluginLogAppended(const QString &id, const QString &line, bool isError);

private:
    xpr::Kernel *m_kernel = nullptr;
    QList<PluginInfo> m_view;
};

} // namespace tychat
