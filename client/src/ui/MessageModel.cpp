#include "ui/MessageModel.h"

#include <QDateTime>

#include <algorithm>

namespace tychat {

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
    if (m.ts <= 0) return who;

    const QDateTime dt = QDateTime::fromMSecsSinceEpoch(m.ts);
    const QDate today = QDate::currentDate();
    const QString when = (dt.date() == today) ? dt.toString(QStringLiteral("HH:mm"))
                                              : dt.toString(QStringLiteral("MM-dd HH:mm"));
    return QStringLiteral("%1 · %2").arg(who, when);
}

QVariant MessageModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_msgs.size()) return QVariant();

    const Message &m = m_msgs.at(index.row());

    switch (role) {
    case Qt::DisplayRole:
    case TextRole:
        return m.text;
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
