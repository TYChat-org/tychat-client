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
