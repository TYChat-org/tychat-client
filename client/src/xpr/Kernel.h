#pragma once

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include "xpr/Manifest.h"

namespace xpr {

class ProcessHost;
class PluginLog;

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

    /** 优雅停止：host.shutdown → terminate → kill */
    void stop(const QString &id);

    /** 立即杀死后重新启动 */
    bool restart(const QString &id, QString *error = nullptr);

    bool isRunning(const QString &id) const;
    PluginState stateOf(const QString &id) const;
    qint64 pidOf(const QString &id) const;

    QStringList logLines(const QString &id) const;

    /** 停止所有进程（析构与退出时调用） */
    void stopAll();

    PluginLog *log() const { return m_log; }

    static QString pluginDirOf(const QString &appDir);
    static bool pluginDirExists(const QString &appDir);
    static QString expandPath(const QString &path);

signals:
    void scanned(int validCount);
    void manifestRejected(const QString &dir, const QString &reason);

    /** 插件实例状态变化（Starting / Ready / Legacy / Crashed / Failed …） */
    void pluginStateChanged(const QString &id, xpr::PluginState state, const QString &detail);
    void pluginLogAppended(const QString &id, const QString &line, bool isError);
    void pluginHandshaked(const QString &id, const QJsonObject &hello);

private:
    const Manifest *findByIdPtr(const QString &id) const;
    void rejectDependencyCycles();
    void handlePluginNotification(const QString &id, const QString &method, const QJsonObject &params);
    void updateState(const QString &id, PluginState state);

    QList<Manifest> m_manifests;
    QList<Rejection> m_rejections;
    QStringList m_removedIds;
    QHash<QString, ProcessHost *> m_hosts;
    PluginLog *m_log = nullptr;
};

} // namespace xpr
