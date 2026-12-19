#pragma once

#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QString>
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

    void track(const QString &pluginId, int callId, Callback cb);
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
};

} // namespace xpr
