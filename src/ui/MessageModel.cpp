#include "ui/MessageModel.h"
#include <QJsonArray>
#include <QJsonObject>

#include <QDateTime>

#include <algorithm>

namespace tychat {

// 只读卡片 → 纯文本卡片块（┌─ 标题 / │ 正文 / │ label：value），按协议上限截断（title 120 / body 4000 / fields 20 / label 40 / value 200）。
static QString cardText(const QJsonObject &card)
{
    if (card.isEmpty()) return QString();
    QString out = QStringLiteral("\n\n");
    const QString title = card.value(QStringLiteral("title")).toString().trimmed().left(120);
    const QString body = card.value(QStringLiteral("body")).toString().trimmed().left(4000);
    if (!title.isEmpty()) out += QStringLiteral("┌─ %1\n").arg(title);
    if (!body.isEmpty()) {
        const QStringList lines = body.split(QLatin1Char('\n'));
        for (const QString &line : lines) out += QStringLiteral("│ %1\n").arg(line);
    }
    const QJsonArray fields = card.value(QStringLiteral("fields")).toArray();
    const int n = qMin(fields.size(), 20);
    for (int i = 0; i < n; ++i) {
        const QJsonObject fo = fields.at(i).toObject();
        const QString label = fo.value(QStringLiteral("label")).toString().left(40);
        const QString value = fo.value(QStringLiteral("value")).toString().left(200);
        out += QStringLiteral("│ %1：%2\n").arg(label, value);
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

    if (m.ts <= 0) return who + via;

    const QDateTime dt = QDateTime::fromMSecsSinceEpoch(m.ts);
    const QDate today = QDate::currentDate();
    const QString when = (dt.date() == today) ? dt.toString(QStringLiteral("HH:mm"))
                                              : dt.toString(QStringLiteral("MM-dd HH:mm"));
    return QStringLiteral("%1 · %2%3").arg(who, when, via);
}

QVariant MessageModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_msgs.size()) return QVariant();

    const Message &m = m_msgs.at(index.row());

    switch (role) {
    case Qt::DisplayRole:
    case TextRole:
        return m.card.isEmpty() ? m.text : m.text + cardText(m.card);
    case CardRole:
        return m.card;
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
