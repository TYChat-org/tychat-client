#include "ui/MessageModel.h"
#include <QJsonArray>
#include <QJsonObject>

#include <QDateTime>

#include <algorithm>

namespace tychat {

// 渲染装饰：角标文本（≤4 个，每个 ≤24 字符）
static QString badgeText(const QJsonObject &decor)
{
    QString out;
    const QJsonArray arr = decor.value(QStringLiteral("badges")).toArray();
    const int n = qMin(arr.size(), 4);
    for (int i = 0; i < n; ++i) {
        const QJsonValue v = arr.at(i);
        const QString t = (v.isObject() ? v.toObject().value(QStringLiteral("text")).toString() : v.toString())
                              .trimmed().left(24);
        if (!t.isEmpty()) out += QStringLiteral(" · [%1]").arg(t);
    }
    return out;
}

MessageModel::MessageModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

void MessageModel::setMessages(const QVector<Message> &msgs)
{
    beginResetModel();
    m_msgs = msgs;
    m_foldExpanded.clear();
    m_cardDone.clear();
    endResetModel();
}

bool MessageModel::appendMessage(const Message &msg)
{
    for (const Message &m : m_msgs) {
        if (m.id == msg.id) return false;
    }

    const int row = int(m_msgs.size());
    beginInsertRows(QModelIndex(), row, row);
    m_msgs.append(msg);
    endInsertRows();
    return true;
}

void MessageModel::reset()
{
    beginResetModel();
    endResetModel();
}

void MessageModel::clear()
{
    beginResetModel();
    m_msgs.clear();
    m_foldExpanded.clear();
    m_cardDone.clear();
    endResetModel();
}

int MessageModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid()) return 0;
    return int(m_msgs.size());
}

QString MessageModel::metaText(const Message &m) const
{
    const QString who = m.mine ? QStringLiteral("我") : m.sender;

    // 插件代发的消息必须显眼：内网聊天里"插件冒充同事说话"是安全问题，不是小功能
    const QString via = m.via.isEmpty()
                            ? QString()
                            : QStringLiteral(" · 由 %1 插件代发").arg(m.via);
    const QString badges = badgeText(m.decor);

    if (m.ts <= 0) return who + via + badges;

    const QDateTime dt = QDateTime::fromMSecsSinceEpoch(m.ts);
    const QDate today = QDate::currentDate();
    const QString when = (dt.date() == today) ? dt.toString(QStringLiteral("HH:mm"))
                                              : dt.toString(QStringLiteral("MM-dd HH:mm"));
    return QStringLiteral("%1 · %2%3%4").arg(who, when, via, badges);
}

QVariant MessageModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_msgs.size()) return QVariant();

    const Message &m = m_msgs.at(index.row());

    switch (role) {
    case Qt::DisplayRole:
    case TextRole:
        return m.text;
    case CardRole:
        return m.card;
    case DecorRole:
        return m.decor;
    case FoldExpandedRole:
        return m_foldExpanded.contains(m.id);
    case CardDoneRole:
        return m_cardDone.value(m.id);
    case IdRole:
        return m.id;
    case SenderRole:
        return m.sender;
    case MetaRole:
        return metaText(m);
    case MineRole:
        return m.mine;
    case StatusRole:
        return int(m.status);
    case SeqRole:
        return qlonglong(m.seq);
    case IsFileRole:
        return m.isFile();
    case FileIdRole:
        return m.file.id;
    case FileNameRole:
        return m.file.name;
    case FileSizeRole:
        return qlonglong(m.file.size);
    default:
        return QVariant();
    }
}

} // namespace tychat

namespace tychat {
Message MessageModel::messageAt(int row) const
{
    if (row < 0 || row >= m_msgs.size()) return Message();
    return m_msgs.at(row);
}
} // namespace tychat

namespace tychat {
bool MessageModel::isFoldExpanded(int row) const
{
    if (row < 0 || row >= m_msgs.size()) return false;
    return m_foldExpanded.contains(m_msgs.at(row).id);
}

void MessageModel::setFoldExpanded(int row, bool expanded)
{
    if (row < 0 || row >= m_msgs.size()) return;
    const QString id = m_msgs.at(row).id;
    if (id.isEmpty()) return;
    if (expanded) m_foldExpanded.insert(id);
    else m_foldExpanded.remove(id);
    const QModelIndex idx = index(row, 0);
    emit dataChanged(idx, idx);
}

void MessageModel::toggleFold(int row)
{
    if (row < 0 || row >= m_msgs.size()) return;
    setFoldExpanded(row, !isFoldExpanded(row));
}

QStringList MessageModel::cardDoneActions(int row) const
{
    if (row < 0 || row >= m_msgs.size()) return QStringList();
    return m_cardDone.value(m_msgs.at(row).id);
}

void MessageModel::markCardActionDone(int row, const QString &actionId)
{
    if (row < 0 || row >= m_msgs.size() || actionId.isEmpty()) return;
    const QString id = m_msgs.at(row).id;
    if (id.isEmpty()) return;
    QStringList &done = m_cardDone[id];
    if (done.contains(actionId)) return;
    done.append(actionId);
    const QModelIndex idx = index(row, 0);
    emit dataChanged(idx, idx);
}
} // namespace tychat
