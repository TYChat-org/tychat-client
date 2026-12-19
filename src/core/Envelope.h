#pragma once

#include <QJsonObject>
#include <QString>

namespace tychat {

/**
 * 协议信封，对应 shared/protocol.md 第 2 节。
 *
 * 注意：排序只认 seq，不认 ts；去重只认 id。
 */
struct Envelope
{
    QString id;
    QString type;
    qint64 ts = 0;
    qint64 seq = 0;
    QString from;
    QString to;
    QString via; // 代发插件 id（可选，信封顶层字段）
    QJsonObject body;
    QString replyTo; // 空字符串表示没有引用

    /** 从 JSON 反序列化；结构非法时 ok 置 false */
    static Envelope fromJson(const QJsonObject &obj, bool *ok = nullptr);

    QJsonObject toJson() const;

    /** 构造一个信封（自动生成 id 与 ts） */
    static Envelope make(const QString &type,
                         const QString &from = QString(),
                         const QString &to = QString(),
                         const QJsonObject &body = QJsonObject(),
                         qint64 seq = 0);

    /** UUIDv7：前 48 位毫秒时间戳，其余随机 */
    static QString newId();

    static bool isChannelTarget(const QString &to);
    static bool isUserTarget(const QString &to);

    /** 两个用户合成稳定私聊频道 ID（与顺序无关） */
    static QString dmChannelId(const QString &a, const QString &b);

    /** 频道的可读名称：`#general` 显示 general，`dm:a:b` 显示私聊 */
    static QString displayNameOf(const QString &channelId);
};

} // namespace tychat
