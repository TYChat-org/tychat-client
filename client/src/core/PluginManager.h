#pragma once

#include <QList>
#include <QObject>
#include <QString>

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
 * 一个插件的元信息，对应 ExPlugin\<id>\plugin.json。
 */
struct PluginInfo
{
    QString id;
    QString name;
    QString version;
    QString type;        // server / tool
    QString entry;       // 相对插件目录的可执行文件
    QString description;
    QString author;
    QString dir;         // 插件目录绝对路径
    bool valid = false;
    bool builtin = false; // type=builtin：官方内置，无独立进程，由主程序渲染

    QList<PluginMenuItem> menuItems;
    PluginPanel panel;
};

/**
 * 插件加载框架。
 *
 * 主程序启动时扫描 <安装目录>\ExPlugin 下的每个子目录，
 * 读取并校验 plugin.json，把合法插件登记下来。
 *
 * 插件通过 plugin.json 的 ui 字段向主程序注入菜单项与侧栏面板，
 * 主程序负责渲染；插件代码本身不会被加载进本进程。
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

    QList<PluginInfo> plugins() const { return m_plugins; }
    int count() const { return int(m_plugins.size()); }

    bool hasType(const QString &type) const;
    PluginInfo findFirst(const QString &type) const;

    /** 插件目录是否存在（用于提示用户） */
    static bool pluginDirExists(const QString &appDir);

    /** ExPlugin 目录的绝对路径 */
    static QString pluginDirOf(const QString &appDir);

    /**
     * 启动插件。
     * @param info 插件信息
     * @param error 失败时写入错误描述
     * @returns 是否成功启动
     */
    bool launch(const PluginInfo &info, QString *error = nullptr);

    /** 展开 %APPDATA%、%LOCALAPPDATA%、%PROGRAMFILES%、%USERPROFILE% 等变量 */
    static QString expandPath(const QString &path);

signals:
    void scanned(int validCount);

private:
    static PluginInfo parseManifest(const QString &pluginDir, const QString &jsonPath);

    QList<PluginInfo> m_plugins;
};

} // namespace tychat
