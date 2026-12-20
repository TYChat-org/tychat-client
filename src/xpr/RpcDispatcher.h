#pragma once

#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QString>

#include "xpr/HostCallbacks.h"

namespace xpr {

class PluginLog;
class RpcChannel;
class TrustStore;
struct Manifest;

/**
 * plugin → host 的 RPC 方法实现（docs/plugin-api.md 第 1.1 节）。
 *
 * 职责边界：
 *   - 校验参数、检查权限、调用 HostCallbacks、回包；
 *   - 不做业务判断（不知道会话是什么），也不知道进程怎么起。
 *
 * 权限策略（M4.5 起）：fail-closed 强制拦截。未授权调用不执行，回 -32003（data.required），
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
     * 注入信任存储。权限判定完全依赖它——**清单只负责声明，不负责授予**。
     * 未注入时所有需要权限的方法都会被拒绝（fail-closed）。
     */
    void setTrustStore(TrustStore *store) { m_trust = store; }

    /**
     * 处理一条插件请求。
     * @param channel 用于回包（result / error）
     */
    void handle(const QString &pluginId, const QString &method, const QJsonValue &id,
                const QJsonObject &params, RpcChannel *channel, const Manifest &manifest);

signals:
    /** UiPanelUpdate 暂存的数据，M3 的渲染器消费 */
    void panelUpdated(const QString &pluginId, const QJsonObject &payload);

    /** 插件调用 host.stop 请求停止自己 */
    void stopRequested(const QString &pluginId);

    /** 权限被使用但未拦截（M2 只记账） */
    void permissionNoted(const QString &pluginId, const QString &permission);
    /** 每次受权限保护调用的结果（审计用）：ok=true 成功，false 被拒 */
    void permissionRecorded(const QString &pluginId, const QString &method, const QString &permission, bool ok);

private:
    /**
     * 检查权限。
     * @returns false 表示已被拒绝（已回 -32003），调用方必须立即 return；
     *          true 表示可以继续
     *
     * 判定链（fail-closed）：
     *   1. 已注入 TrustStore，否则拒绝
     *   2. 用户确认过的清单哈希 == 当前清单哈希（即「已信任」）
     *   3. 用户授予的权限列表包含该权限
     * 插件自己写在 plugin.json 里的 permissions **不是**授权，只是申请。
     */
    bool checkPermission(const QString &pluginId, const QString &permission,
                         const Manifest &manifest, const QString &method,
                         RpcChannel *channel, const QJsonValue &id);

    QString storagePath(const QString &pluginId) const;

    HostCallbacks m_callbacks;
    PluginLog *m_log = nullptr;
    TrustStore *m_trust = nullptr;
};

} // namespace xpr
