#pragma once

#include <QColor>
#include <QRectF>
#include <QStyledItemDelegate>

namespace tychat {

/**
 * 消息气泡自绘。
 *
 * 自己的消息右对齐、深蓝气泡白字；别人的左对齐、浅灰气泡深色字。
 * 头像取昵称首字，颜色由昵称哈希决定。
 */
class MessageBubbleDelegate : public QStyledItemDelegate
{
    Q_OBJECT

public:
    explicit MessageBubbleDelegate(QObject *parent = nullptr) : QStyledItemDelegate(parent) {}

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override;

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;

    /** 气泡最大宽度占视口比例 */
    void setMaxBubbleRatio(qreal ratio) { m_maxRatio = ratio; }

private:
    struct Layout
    {
        QRectF bubble;
        QRectF text;
        QRectF avatar;
        QRectF meta;
        QSizeF textSize;
        // 卡片/装饰附加块（只读）：外框 + 文本区 + 尺寸
        bool hasExtra = false;
        QRectF extraBox;
        QRectF extraText;
        QSizeF extraSize;
        qreal totalHeight = 0;
        bool mine = false;
    };

    Layout computeLayout(const QStyleOptionViewItem &option, const QModelIndex &index) const;

    qreal m_maxRatio = 0.68;
};

} // namespace tychat
