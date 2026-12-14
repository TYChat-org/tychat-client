#include "ui/ConversationDelegate.h"

#include <QFontMetrics>
#include <QPainter>
#include <QStyle>
#include <QStyleOptionViewItem>

#include "ui/Theme.h"

namespace tychat {

ConversationDelegate::ConversationDelegate(QObject *parent)
    : QStyledItemDelegate(parent)
{
}

QSize ConversationDelegate::sizeHint(const QStyleOptionViewItem &option,
                                     const QModelIndex &index) const
{
    Q_UNUSED(index);
    const int w = option.rect.width() > 0 ? option.rect.width() : 200;
    return QSize(w, 56);
}

void ConversationDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option,
                                 const QModelIndex &index) const
{
    const ThemeColors &c = Theme::instance().colors();

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);

    const QRect r = option.rect;
    const bool selected = (option.state & QStyle::State_Selected) != 0;
    const bool hovered = (option.state & QStyle::State_MouseOver) != 0;

    // ---- 背景 ----
    if (selected) {
        painter->setPen(Qt::NoPen);
        painter->setBrush(c.selectionBg);
        painter->drawRoundedRect(r.adjusted(4, 2, -4, -2), 6, 6);
    } else if (hovered) {
        painter->setPen(Qt::NoPen);
        painter->setBrush(c.buttonHover);
        painter->drawRoundedRect(r.adjusted(4, 2, -4, -2), 6, 6);
    }

    const int padX = 12;
    const int padY = 8;
    const int timeW = 52;
    const int badgeD = 18;
    const int gap = 8;

    const QString title = index.data(TitleRole).toString();
    const QString preview = index.data(PreviewRole).toString();
    const QString when = index.data(TimeRole).toString();
    const int unread = index.data(UnreadRole).toInt();
    const bool hasBadge = unread > 0;

    QFont titleFont = option.font;
    titleFont.setBold(true);

    QFont previewFont = option.font;
    previewFont.setPointSizeF(qMax(8.0, previewFont.pointSizeF() - 1.0));

    QFont timeFont = option.font;
    timeFont.setPointSizeF(qMax(8.0, timeFont.pointSizeF() - 1.5));

    const int left = r.left() + padX;
    const int right = r.right() - padX;

    // ---- 时间（右上）----
    painter->setFont(timeFont);
    painter->setPen(c.textDim);
    const QFontMetrics timeFm(timeFont);
    const QRect timeRect(right - timeW, r.top() + padY, timeW, timeFm.height());
    painter->drawText(timeRect, Qt::AlignRight | Qt::AlignVCenter,
                      timeFm.elidedText(when, Qt::ElideRight, timeW));

    // ---- 未读徽标（右侧居中）----
    if (hasBadge) {
        const QRect badgeRect(right - badgeD, r.center().y() - badgeD / 2 + 5, badgeD, badgeD);
        painter->setPen(Qt::NoPen);
        painter->setBrush(c.accent);
        painter->drawEllipse(badgeRect);

        QFont bf = option.font;
        bf.setPointSizeF(8.0);
        bf.setBold(true);
        painter->setFont(bf);
        painter->setPen(Qt::white);
        const QString num = unread > 99 ? QStringLiteral("99+") : QString::number(unread);
        painter->drawText(badgeRect, Qt::AlignCenter, num);
    }

    // ---- 标题 ----
    const int titleW = qMax(40, right - timeW - left - gap);
    painter->setFont(titleFont);
    painter->setPen(selected ? c.selectionText : c.text);
    const QFontMetrics titleFm(titleFont);
    const QRect titleRect(left, r.top() + padY, titleW, titleFm.height());
    painter->drawText(titleRect, Qt::AlignLeft | Qt::AlignVCenter,
                      titleFm.elidedText(title, Qt::ElideRight, titleW));

    // ---- 预览 ----
    const int previewW = qMax(40, right - left - (hasBadge ? badgeD + gap : 0));
    painter->setFont(previewFont);
    painter->setPen(c.textDim);
    const QFontMetrics prevFm(previewFont);
    const QRect prevRect(left, titleRect.bottom() + 1, previewW, prevFm.height());
    painter->drawText(prevRect, Qt::AlignLeft | Qt::AlignVCenter,
                      prevFm.elidedText(preview, Qt::ElideRight, previewW));

    painter->restore();
}

} // namespace tychat
