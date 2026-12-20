#pragma once

#include <QJsonArray>
#include <QJsonObject>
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
    /** 以用户身份发消息；成功返回消息 id（失败返回空并写 error）；card 可选（插件发卡片时内核已强制 card.plugin=插件 id） */
    std::function<QString(const QString &conversationId, const QString &text,
                          const QString &viaPluginId, const QJsonObject &card, QString *error)>
        sendMessage;

    /** 会话列表（插件可见字段子集） */
    std::function<QJsonArray()> conversations;

    /** 历史消息（插件可见字段子集） */
    std::function<QJsonArray(const QString &conversationId, int limit)> history;

    /** 桌面通知 */
    std::function<void(const QString &pluginId, const QString &title, const QString &body)> notify;

    /** 状态栏文本（slot: StatusbarLeft / StatusbarRight） */
    std::function<void(const QString &slot, const QString &text, int ttlMs)> setStatusBar;

    // ---- 文件传输宿主代理（HostFile*，权限 FileTransfer）----

    /**
     * 当前文件服务会话参数：{host, port, token, maxSize}；未启用时返回空对象。
     * 插件可据此用自己的 HTTP 客户端做上传/下载与 Range 续传。
     */
    std::function<QJsonObject()> fileService;

    /** 宿主弹文件选择/保存对话框：返回 {path} 或 {cancelled:true} */
    std::function<QJsonObject(bool save, const QString &suggestedName)> filePick;

    /** 发送 kind=file 消息；成功返回消息 id（失败返回空并写 error） */
    std::function<QString(const QString &conversationId, const QJsonObject &fileMeta,
                          QString *error)>
        sendFileMessage;

    /**
     * 宿主代理上传：由宿主内置 FileClient 实际完成（插件也可以自己 HTTP）。
     * path 为本地路径；done({ok:true, meta}) 或 done({ok:false, error})，可异步调用。
     */
    std::function<void(const QString &pluginId, const QString &path,
                       std::function<void(const QJsonObject &)> done)>
        fileUpload;

    /** 宿主代理下载：done({ok:true, savePath}) 或 done({ok:false, error})，可异步调用 */
    std::function<void(const QString &pluginId, const QString &fileId, const QString &savePath,
                       std::function<void(const QJsonObject &)> done)>
        fileDownload;

    bool isValid() const { return bool(sendMessage) && bool(conversations); }
};

} // namespace xpr
