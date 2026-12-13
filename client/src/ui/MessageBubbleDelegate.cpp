#include "ui/MessageBubbleDelegate.h"

#include <QAbstractTextDocumentLayout>
#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>
#include <QTextDocument>

#include "ui/MessageModel.h"
#include "ui/Theme.h"

namespace tychat {

namespace {

constexpr qreal kSideMargin = 14.0;
constexpr qreal kAvatarSize = 34.0;
constexpr qreal kAvatarGap = 8.0;
constexpr qreal kPadX = 12.0;
constexpr qreal kPadY = 9.0;
constexpr qreal kMetaHeight = 15.0;
constexpr qreal kMetaGap = 3.0;
constexpr qreal kItemBottom = 8.0;
constexpr qreal kMinBubbleWidth = 56.0;

QColor avatarColor(const QString &name)
{
    const uint h = qHash(name.isEmpty() ? QStringLiteral("?") : name);
    // 深色主题下压暗一点，避免圆点过于刺眼
    const int v = Theme::instance().isDark() ? 170 : 205;
    return QColor::fromHsv(int(h % 360), 95, v);
}

QString humanSize(qint64 bytes)
{
    if (bytes < 1024) return QStringLiteral("%1 B").arg(bytes);
    if (bytes < 1024 * 1024) return QStringLiteral("%1 KB").arg(bytes / 1024.0, 0, 'f', 1);
    if (bytes < 1024LL * 1024 * 1024) return QStringLiteral("%1 MB").arg(bytes / 1024.0 / 1024.0, 0, 'f', 1);
    return QStringLiteral("%1 GB").arg(bytes / 1024.0 / 1024.0 / 1024.0, 0, 'f', 2);
}

QString avatarLetter(const QString &name)
{
    if (name.isEmpty()) return QStringLiteral("?");
    // 取第一个码点（处理中文/emoji 时取首字符即可）
    return name.left(1).toUpper();
}

} // namespace

MessageBubbleDelegate::Layout MessageBubbleDelegate::computeLayout(
    const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    Layout L;
    L.mine = index.data(MessageModel::MineRole).toBool();

    const bool isFile = index.data(MessageModel::IsFileRole).toBool();
    const QString fileName = index.data(MessageModel::FileNameRole).toString();
    const qint64 fileSize = index.data(MessageModel::FileSizeRole).toLongLong();

    const QString text = isFile
        ? QStringLiteral("📎 %1\n%2").arg(fileName, humanSize(fileSize))
        : index.data(MessageModel::TextRole).toString();

    const QString meta = index.data(MessageModel::MetaRole).toString();
    const QString sender = index.data(MessageModel::SenderRole).toString();

    QFont bodyFont = option.font;
    bodyFont.setPointSizeF(qMax(9.0, bodyFont.pointSizeF()));

    const qreal viewW = option.rect.width() > 0 ? option.rect.width() : 400.0;
    const qreal maxTextW = qMax<qreal>(120.0, viewW * m_maxRatio - kPadX * 2 - kAvatarSize - kAvatarGap);

    QTextDocument doc;
    doc.setDefaultFont(bodyFont);
    doc.setDocumentMargin(0);
    doc.setPlainText(text);

    doc.setTextWidth(-1);
    const qreal idealW = doc.idealWidth();
    const qreal textW = qBound<qreal>(40.0, idealW, maxTextW);
    doc.setTextWidth(textW);
    const QSizeF textSize(textW, doc.size().height());
    L.textSize = textSize;

    const qreal bubbleW = qMax<qreal>(kMinBubbleWidth, textSize.width() + kPadX * 2);
    const qreal bubbleH = textSize.height() + kPadY * 2;

    const qreal top = kMetaHeight + kMetaGap;
    const qreal right = viewW - kSideMargin;
    const qreal left = kSideMargin;

    if (L.mine) {
        L.bubble = QRectF(right - kAvatarSize - kAvatarGap - bubbleW, top, bubbleW, bubbleH);
        L.avatar = QRectF(right - kAvatarSize, top, kAvatarSize, kAvatarSize);
    } else {
        L.avatar = QRectF(left, top, kAvatarSize, kAvatarSize);
        L.bubble = QRectF(left + kAvatarSize + kAvatarGap, top, bubbleW, bubbleH);
    }

    L.text = QRectF(L.bubble.left() + kPadX, L.bubble.top() + kPadY, textSize.width(),
                    textSize.height());
    L.meta = QRectF(L.bubble.left(), 0, qMax<qreal>(bubbleW, 120.0), kMetaHeight);

    // 待发送 / 失败时底部要多留一行状态文字，否则会被下一条消息压住
    const int status = index.data(MessageModel::StatusRole).toInt();
    const bool hasStatus = (status == 0 || status == 2);

    L.totalHeight = top + qMax(bubbleH, kAvatarSize) + kItemBottom + (hasStatus ? 15.0 : 0.0);
    Q_UNUSED(meta);
    Q_UNUSED(sender);
    return L;
}

QSize MessageBubbleDelegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    const Layout L = computeLayout(option, index);
    const qreal w = option.rect.width() > 0 ? option.rect.width() : 400.0;
    return QSize(int(w), int(L.totalHeight));
}

void MessageBubbleDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option,
                                  const QModelIndex &index) const
{
    if (!index.isValid()) return;

    const Layout L = computeLayout(option, index);
    const bool isFile = index.data(MessageModel::IsFileRole).toBool();
    const QString fileName = index.data(MessageModel::FileNameRole).toString();
    const qint64 fileSize = index.data(MessageModel::FileSizeRole).toLongLong();

    const QString text = isFile
        ? QStringLiteral("📎 %1\n%2").arg(fileName, humanSize(fileSize))
        : index.data(MessageModel::TextRole).toString();

    const QString meta = index.data(MessageModel::MetaRole).toString();
    const QString sender = index.data(MessageModel::SenderRole).toString();
    const int status = index.data(MessageModel::StatusRole).toInt();

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->translate(option.rect.topLeft());

    // ---- 元信息（名字 · 时间） ----
    QFont metaFont = option.font;
    metaFont.setPointSizeF(qMax(7.5, option.font.pointSizeF() - 1.5));
    const ThemeColors &c = Theme::instance().colors();
    painter->setFont(metaFont);
    painter->setPen(c.textDim);

    QRectF metaRect = L.meta;
    if (L.mine) {
        metaRect.setRight(L.avatar.right());
    }
    painter->drawText(metaRect, Qt::AlignRight | Qt::AlignVCenter, meta);

    // ---- 头像 ----
    painter->setPen(Qt::NoPen);
    painter->setBrush(avatarColor(sender));
    painter->drawEllipse(L.avatar);

    QFont avatarFont = option.font;
    avatarFont.setPointSizeF(qMax(9.5, option.font.pointSizeF()));
    avatarFont.setBold(true);
    painter->setFont(avatarFont);
    painter->setPen(c.avatarText);
    painter->drawText(L.avatar, Qt::AlignCenter, avatarLetter(L.mine ? QStringLiteral("我") : sender));

    // ---- 气泡 ----
    QPainterPath path;
    path.addRoundedRect(L.bubble, 10.0, 10.0);
    painter->setPen(Qt::NoPen);
    painter->setBrush(L.mine ? c.bubbleMine : c.bubbleOther);
    painter->drawPath(path);

    // ---- 正文 ----
    QFont bodyFont = option.font;
    bodyFont.setPointSizeF(qMax(9.0, option.font.pointSizeF()));
    QTextDocument doc;
    doc.setDefaultFont(bodyFont);
    doc.setDocumentMargin(0);
    doc.setPlainText(text);
    doc.setTextWidth(L.textSize.width());

    painter->save();
    painter->translate(L.text.topLeft());
    const QColor bodyColor = L.mine ? c.bubbleMineText : c.bubbleOtherText;
    painter->setPen(bodyColor);

    QAbstractTextDocumentLayout::PaintContext ctx;
    ctx.palette.setColor(QPalette::Text, bodyColor);
    ctx.clip = QRectF(0, 0, L.textSize.width(), L.textSize.height());
    doc.documentLayout()->draw(painter, ctx);
    painter->restore();

    // ---- 发送状态 ----
    if (status == 0 /*Pending*/ || status == 2 /*Failed*/) {
        QFont tiny = option.font;
        tiny.setPointSizeF(qMax(7.5, option.font.pointSizeF() - 1.5));
        painter->setFont(tiny);
        painter->setPen(status == 2 ? c.danger : c.textDim);

        const QString mark = status == 2 ? QStringLiteral("发送失败") : QStringLiteral("发送中…");
        painter->drawText(QRectF(L.bubble.left(), L.bubble.bottom() + 1, L.bubble.width(), 14),
                          Qt::AlignRight, mark);
    }

    painter->restore();
}

} // namespace tychat
