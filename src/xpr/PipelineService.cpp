#include "xpr/PipelineService.h"

#include <QJsonValue>

#include <algorithm>
#include <utility>

#include "plugin-api.h"
#include "xpr/PluginLog.h"
#include "xpr/ProcessHost.h"
#include "xpr/RpcChannel.h"

namespace xpr {

namespace {

/** 单个插件响应管道的上限：跨进程往返给到 80 ms，超出按 pass 放行 */
constexpr int kPipelinePluginTimeoutMs = 80;

} // namespace

PipelineService::PipelineService(Pipeline *pipeline, PluginLog *log)
    : m_pipeline(pipeline)
    , m_log(log)
{
    m_pipeline->setParticipantProvider([this](Pipeline::Stage stage) {
        return participants(stage);
    });
    m_pipeline->setInvoker([this](const QString &pluginId, Pipeline::Stage stage,
                                  const QJsonObject &message,
                                  std::function<void(const QJsonObject &)> callback) {
        invoke(pluginId, stage, message, std::move(callback));
    });
}

void PipelineService::setSources(std::function<const QList<Manifest> &()> manifests,
                                 std::function<ProcessHost *(const QString &)> hostOf)
{
    m_manifests = std::move(manifests);
    m_hostOf = std::move(hostOf);
}

void PipelineService::run(Pipeline::Stage stage, const QJsonObject &message, int budgetMs,
                          std::function<void(const Pipeline::Result &)> done)
{
    m_pipeline->run(stage, message, budgetMs, std::move(done));
}

void PipelineService::track(const QString &pluginId, int callId, Callback cb)
{
    const QString key = pluginId + QLatin1Char('#') + QString::number(callId);
    m_calls.insert(key, std::move(cb));
}

void PipelineService::finishCall(const QString &pluginId, int callId, const QJsonValue &result,
                                 int code, const QString &message)
{
    const QString key = pluginId + QLatin1Char('#') + QString::number(callId);
    const auto it = m_calls.find(key);
    if (it == m_calls.end()) return;

    auto callback = it.value();
    m_calls.erase(it);

    const bool ok = (code == 0);
    if (!ok) {
        m_log->append(pluginId,
                      QStringLiteral("[内核] 请求失败（%1），按 pass 放行").arg(message), true);
    }
    callback(ok, ok ? result.toObject() : QJsonObject());
}

QStringList PipelineService::participants(Pipeline::Stage stage) const
{
    if (!m_manifests || !m_hostOf) return QStringList();
    const QString stageName = Pipeline::stageName(stage);

    struct Entry
    {
        int priority;
        QString id;
    };
    QList<Entry> entries;

    for (const Manifest &m : m_manifests()) {
        bool participates = false;
        int priority = 100;
        for (const PipelineContribution &p : m.pipelines) {
            if (p.stage != stageName) continue;
            participates = true;
            priority = p.priority;
            break;
        }
        if (!participates) continue;

        // 只有已经握手成功（Ready）且通道可用的进程才能响应管道；
        // 握手前 / 失联失败的插件不能占管道预算
        const ProcessHost *host = m_hostOf(m.id);
        if (!host || host->state() != PluginState::Ready || !host->channel()) continue;

        entries.append({ priority, m.id });
    }

    // 小优先级先执行；同优先级按 id 稳定排序，保证结果可复现
    std::sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
        if (a.priority != b.priority) return a.priority < b.priority;
        return a.id < b.id;
    });

    QStringList out;
    for (const Entry &e : entries) out.append(e.id);
    return out;
}

void PipelineService::invoke(const QString &pluginId, Pipeline::Stage stage,
                             const QJsonObject &message,
                             std::function<void(const QJsonObject &)> callback)
{
    ProcessHost *host = m_hostOf ? m_hostOf(pluginId) : nullptr;
    if (!host || host->state() != PluginState::Ready || !host->channel()) {
        if (callback) callback(QJsonObject());
        return;
    }

    QJsonObject params;
    params.insert(QStringLiteral("stage"), Pipeline::stageName(stage));
    params.insert(QStringLiteral("message"), message);

    const int callId = host->channel()->call(QString::fromLatin1(methods::kHostPipelineInvoke),
                                             params, kPipelinePluginTimeoutMs);
    if (m_trace) {
        m_log->append(pluginId,
                      QStringLiteral("[trace] → HostPipelineInvoke #%1").arg(callId), false);
    }
    track(pluginId, callId, [callback](bool ok, const QJsonObject &result) {
        if (callback) callback(ok ? result : QJsonObject());
    });
}

} // namespace xpr
