#pragma once

#include <QStyledItemDelegate>

namespace tychat {

/**
 * 会话列表项绘制：两行（标题 / 最后一条消息）+ 右上角时间 + 未读徽标。
 *
 * 用自定义 delegate 而不是 item->setText，是因为默认 delegate 只能画单行，
 * 塞 \n 进去行高不可控、也没法把预览做成灰色。
 *
 * 数据全部通过 item 的 role 读取，控件侧只需要 setData。
 */
class ConversationDelegate : public QStyledItemDelegate
{
    Q_OBJECT

public:
    enum Role
    {
        TitleRole = Qt::UserRole + 20, // QString 标题
        PreviewRole,                   // QString 最后一条消息预览
        TimeRole,                      // QString 时间（HH:mm / MM-dd）
        UnreadRole,                    // int 未读数
    };

    explicit ConversationDelegate(QObject *parent = nullptr);

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override;
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;
};

} // namespace tychat
