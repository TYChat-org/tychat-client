#pragma once

#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QString>

#include "xpr/HostCallbacks.h"

namespace xpr {

class PluginLog;
class RpcChannel;
struct Manifest;

/**
 * plugin → host 的 RPC 方法实现（docs/plugin-api.md 第 1.1 节）。
 *
 * 职责边界：
 *   - 校验参数、检查权限、调用 HostCallbacks、回包；
 *   - 不做业务判断（不知道会话是什么），也不知道进程怎么起。
 *
 * 权限策略（M2）：只记录不拦截。未授权调用仍会执行，但会发 permissionNoted，
 * 供 M4 打开真拦截前观察一个版本周期。
 */
class RpcDispatcher : public QObject
{
    Q_OBJECT

public:
    explicit RpcDispatcher(QObject *parent = nullptr);

    void setCallbacks(const HostCallbacks &callbacks) { m_callbacks = callbacks; }
    void setLog(PluginLog *log) { m_log = log; }

    /**
     * 处理一条插件请求。
     * @param channel 用于回包（result / error）
     */
    void handle(const QString &pluginId, const QString &method, const QJsonValue &id,
                const QJsonObject &params, RpcChannel *channel, const Manifest &manifest);

signals:
    /** ui.panel.update 暂存的数据，M3 的渲染器消费 */
    void panelUpdated(const QString &pluginId, const QJsonObject &payload);

    /** 插件调用 host.stop 请求停止自己 */
    void stopRequested(const QString &pluginId);

    /** 权限被使用但未拦截（M2 只记账） */
    void permissionNoted(const QString &pluginId, const QString &permission);

private:
    /**
     * 检查并记录一次权限使用。
     * @returns false 表示已被拒绝（已回 -32003），调用方必须立即 return；
     *          true 表示可以继续（权限已声明，或处于 advisory 模式）
     */
    bool checkPermission(const QString &pluginId, const QString &permission,
                         const Manifest &manifest, const QString &method,
                         RpcChannel *channel, const QJsonValue &id);

    QString storagePath(const QString &pluginId) const;

    HostCallbacks m_callbacks;
    PluginLog *m_log = nullptr;
};

} // namespace xpr
