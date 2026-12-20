#pragma once

#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QString>
#include <QSet>
#include <QStringList>

#include <functional>

#include "xpr/Manifest.h"
#include "xpr/Pipeline.h"

namespace xpr {

class PluginLog;
class ProcessHost;

/**
 * 管道服务（从 Kernel 拆出）：
 *   - 持有的 Pipeline 实例（按 priority 串行调用插件中间件）
 *   - 参与者筛选（Ready 且声明了对应阶段的插件）
 *   - 待回包调用表（管道与 HostPing 共用；由插件 rpcCallFinished 驱动）
 */
class PipelineService
{
public:
    using Callback = std::function<void(bool ok, const QJsonObject &result)>;

    PipelineService(Pipeline *pipeline, PluginLog *log);
    void setSources(std::function<const QList<Manifest> &()> manifests,
                    std::function<ProcessHost *(const QString &)> hostOf);

    void run(Pipeline::Stage stage, const QJsonObject &message, int budgetMs,
             std::function<void(const Pipeline::Result &)> done);
    bool isBusy() const { return m_pipeline && m_pipeline->isBusy(); }
    Pipeline *pipeline() const { return m_pipeline; }

    /** 追踪开关：把 HostPipelineInvoke 发起记录写入插件日志（[trace] → 行） */
    void setTraceEnabled(bool enabled) { m_trace = enabled; }

    /**
     * 管道超时计数/熔断（P2 技术债 #5）：管道调用连续超时达到阈值后熔断该插件，
     * 冷却期内从参与者中跳过（调用方的回调也照常按 pass 放行）；成功回包清零连续计数。
     * 默认阈值 3 次、冷却 30 s；测试可调小。
     */
    void setTimeoutCircuit(int threshold, qint64 cooldownMs);
    bool isCircuitOpen(const QString &pluginId) const;
    int timeoutCount(const QString &pluginId) const;

    /** pipelineCall=true 时把这次调用计入管道超时统计（invoke 内部用 true；其它调用默认 false 不计） */
    void track(const QString &pluginId, int callId, Callback cb, bool pipelineCall = false);
    void finishCall(const QString &pluginId, int callId, const QJsonValue &result,
                    int code, const QString &message);

private:
    QStringList participants(Pipeline::Stage stage) const;
    void invoke(const QString &pluginId, Pipeline::Stage stage, const QJsonObject &message,
                std::function<void(const QJsonObject &)> callback);

    Pipeline *m_pipeline = nullptr; // 归 Kernel 所有（QObject 父子关系）
    PluginLog *m_log = nullptr;
    std::function<const QList<Manifest> &()> m_manifests;
    std::function<ProcessHost *(const QString &)> m_hostOf;
    QHash<QString, std::function<void(bool, const QJsonObject &)>> m_calls;
    bool m_trace = false;
    // 管道超时计数/熔断状态（m_circuitUntil 在 const 的 participants() 中读取，过期后 lazy 自动恢复）
    QHash<QString, int> m_timeouts;
    mutable QHash<QString, qint64> m_circuitUntil;
    QSet<QString> m_pipelineCalls;
    int m_timeoutThreshold = 3;
    qint64 m_circuitCooldownMs = 30000;
};

} // namespace xpr
