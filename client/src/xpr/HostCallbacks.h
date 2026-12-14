#pragma once

#include <QJsonArray>
#include <QString>

#include <functional>

namespace xpr {

/**
 * 内核需要主程序提供的业务能力。
 *
 * 内核自己不认识「会话」「消息」（见设计原则：内核不认业务），
 * 所以这些能力由主程序以回调形式注入，内核只负责转发与权限记账。
 *
 * 全部回调都在主线程调用。
 */
struct HostCallbacks
{
    /** 以用户身份发消息；成功返回消息 id（失败返回空并写 error） */
    std::function<QString(const QString &conversationId, const QString &text,
                          const QString &viaPluginId, QString *error)>
        sendMessage;

    /** 会话列表（插件可见字段子集） */
    std::function<QJsonArray()> conversations;

    /** 历史消息（插件可见字段子集） */
    std::function<QJsonArray(const QString &conversationId, int limit)> history;

    /** 桌面通知 */
    std::function<void(const QString &pluginId, const QString &title, const QString &body)> notify;

    /** 状态栏文本（slot: statusbar.left / statusbar.right） */
    std::function<void(const QString &slot, const QString &text, int ttlMs)> setStatusBar;

    bool isValid() const { return bool(sendMessage) && bool(conversations); }
};

} // namespace xpr
