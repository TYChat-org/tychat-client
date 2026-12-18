#pragma once

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QString>

#include <functional>

class QTimer;

namespace xpr {

class PluginLog;
class ProcessHost;

/**
 * 插件存活监控（从 Kernel 拆出）：
 * 定期对 Ready 插件发 HostPing；连续无响应达到阈值时终止进程（走重启/熔断）。
 * 依赖 Kernel 注入的 hosts 视图与调用表（PipelineService::track）。
 */
class HealthMonitor : public QObject
{
    Q_OBJECT

public:
    using TrackFn = std::function<void(const QString &pluginId, int callId,
                                       std::function<void(bool ok, const QJsonObject &result)> cb)>;

    explicit HealthMonitor(PluginLog *log, QObject *parent = nullptr);

    void setSources(std::function<const QHash<QString, ProcessHost *> &()> hosts, TrackFn track);
    void start();
    void reset(const QString &pluginId);

private slots:
    void poll();

private:
    PluginLog *m_log = nullptr;
    std::function<const QHash<QString, ProcessHost *> &()> m_hosts;
    TrackFn m_track;
    QHash<QString, int> m_failures;
    QTimer *m_timer = nullptr;
};

} // namespace xpr
