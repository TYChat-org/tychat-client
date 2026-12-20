#pragma once

#include <QAbstractListModel>
#include <QHash>
#include <QSet>
#include <QStringList>
#include <QVector>

#include "core/SessionStore.h"

namespace tychat {

/**
 * 某个会话的消息列表模型。
 * 持有消息副本，避免与 SessionStore 的生命周期耦合。
 */
class MessageModel : public QAbstractListModel
{
    Q_OBJECT

public:
    enum Role {
        IdRole = Qt::UserRole + 1,
        TextRole,
        SenderRole,
        MetaRole,   // "张三 · 09:41"
        MineRole,
        StatusRole,
        SeqRole,
        IsFileRole,
        FileIdRole,
        FileNameRole,
        FileSizeRole,
        CardRole,   // 只读卡片（QJsonObject，env.body.card）
        DecorRole,  // 渲染装饰（QJsonObject，env.body.decor）
        FoldExpandedRole, // 折叠块（decor.fold）是否展开（bool）
        CardDoneRole,     // 该消息已完成的卡片动作 id 列表（QStringList，本地状态）
    };
    Q_ENUM(Role)

    explicit MessageModel(QObject *parent = nullptr);

    /** 整体替换（切换会话时） */
    void setMessages(const QVector<Message> &msgs);

    /** 追加一条（已存在同 id 则忽略） */
    bool appendMessage(const Message &msg);

    /** 重新从来源拉取全部（状态变化时用） */
    void reset();

    void clear();

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;

    /** 取第 row 条消息的快照（row 越界返回空 Message） */
    Message messageAt(int row) const;

    /** 折叠块（decor.fold）展开状态：按消息 id 记录，默认折叠 */
    bool isFoldExpanded(int row) const;
    void setFoldExpanded(int row, bool expanded);
    void toggleFold(int row);

    /** 卡片动作已处理状态（本地）：cardDoneActions 返回已完成 action id；markCardActionDone 幂等标记 */
    QStringList cardDoneActions(int row) const;
    void markCardActionDone(int row, const QString &actionId);

private:
    QString metaText(const Message &m) const;

    QVector<Message> m_msgs;
    QSet<QString> m_foldExpanded;
    QHash<QString, QStringList> m_cardDone; // messageId -> 已完成的卡片动作 id（本地）
};

} // namespace tychat
