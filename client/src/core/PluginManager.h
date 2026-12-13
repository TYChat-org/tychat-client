#pragma once

#include <QList>
#include <QObject>
#include <QString>

namespace tychat {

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
};

/**
 * 插件加载框架。
 *
 * 主程序启动时扫描 <安装目录>\ExPlugin 下的每个子目录，
 * 读取并校验 plugin.json，把合法插件登记下来。
 *
 * 只做「发现」和「启动」，不加载插件代码到本进程，
 * 插件以独立进程运行，互不影响。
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

signals:
    void scanned(int validCount);

private:
    static PluginInfo parseManifest(const QString &pluginDir, const QString &jsonPath);

    QList<PluginInfo> m_plugins;
};

} // namespace tychat
