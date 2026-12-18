#include "xpr/HealthMonitor.h"

#include <QTimer>

#include "plugin-api.h"
#include "xpr/PluginLog.h"
#include "xpr/ProcessHost.h"
#include "xpr/RpcChannel.h"

namespace xpr {

namespace {

/** HostPing 的存活判定窗口 */
constexpr int kPingTimeoutMs = 2000;
/** 存活检查间隔 */
constexpr int kPingIntervalMs = 30000;
/** 连续无响应达到这个次数：判定失联，终止进程并走重启/熔断 */
constexpr int kPingFailThreshold = 2;

} // namespace

HealthMonitor::HealthMonitor(PluginLog *log, QObject *parent)
    : QObject(parent)
    , m_log(log)
{
}

void HealthMonitor::setSources(std::function<const QHash<QString, ProcessHost *> &()> hosts,
                               TrackFn track)
{
    m_hosts = std::move(hosts);
    m_track = std::move(track);
}

void HealthMonitor::start()
{
    if (!m_timer) {
        m_timer = new QTimer(this);
        m_timer->setInterval(kPingIntervalMs);
        connect(m_timer, &QTimer::timeout, this, &HealthMonitor::poll);
    }
    m_timer->start();
}

void HealthMonitor::reset(const QString &pluginId)
{
    m_failures.remove(pluginId);
}

void HealthMonitor::poll()
{
    if (!m_hosts) return;
    const QHash<QString, ProcessHost *> &hosts = m_hosts();
    for (auto it = hosts.constBegin(); it != hosts.constEnd(); ++it) {
        ProcessHost *host = it.value();
        if (!host || !host->channel()) continue;
        if (host->state() != PluginState::Ready) continue;

        const QString pluginId = it.key();
        const int callId = host->channel()->call(QString::fromLatin1(methods::kHostPing),
                                                 QJsonObject(), kPingTimeoutMs);
        m_track(pluginId, callId, [this, pluginId](bool ok, const QJsonObject &) {
            if (ok) {
                m_failures.remove(pluginId);
                return;
            }
            const int fails = m_failures.value(pluginId) + 1;
            m_failures.insert(pluginId, fails);
            if (fails < kPingFailThreshold) {
                m_log->append(pluginId,
                              QStringLiteral("[内核] HostPing 无响应（%1/%2）")
                                  .arg(fails)
                                  .arg(kPingFailThreshold),
                              true);
                return;
            }
            m_failures.remove(pluginId);
            if (!m_hosts) return;
            ProcessHost *h = m_hosts().value(pluginId);
            if (h && h->state() == PluginState::Ready) {
                h->terminateUnresponsive();
            }
        });
    }
}

} // namespace xpr
