#include "ui/MessageBubbleDelegate.h"

#include <QAbstractTextDocumentLayout>
#include <QFontMetricsF>
#include <QJsonArray>
#include <QJsonObject>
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

constexpr qreal kCardPad = 6.0;
constexpr qreal kCardGap = 6.0;

// 卡片/装饰的唯一呈现：带主题色的 HTML（delegate 布局与绘制共用；上限与 MessageModel 一致）
// 专属配色：标题/折叠/链接/边框用 accent；已处理动作/已提交表单用 online 绿；字段标签与描述用 textDim；正文用气泡文字色
QString extraHtml(const QJsonObject &card, const QJsonObject &decor, bool foldExpanded,
                  const QStringList &doneActions, const QColor &bodyColor)
{
    const ThemeColors &c = Theme::instance().colors();
    const QString accent = c.accent.name();
    const QString dim = c.textDim.name();
    const QString ok = c.online.name();
    const QString body = bodyColor.name();
    const auto div = [](const QString &style, const QString &content) {
        return style.isEmpty() ? QStringLiteral("<div>%1</div>").arg(content)
                               : QStringLiteral("<div style=\"%1\">%2</div>").arg(style, content);
    };
    QString out;
    if (!card.isEmpty()) {
        const QString title = card.value(QStringLiteral("title")).toString().trimmed().left(120);
        const QString text = card.value(QStringLiteral("body")).toString().trimmed().left(4000);
        if (!title.isEmpty())
            out += div(QStringLiteral("font-weight:600; color:%1;").arg(accent), title.toHtmlEscaped());
        if (!text.isEmpty())
            out += div(QStringLiteral("color:%1;").arg(body),
                       text.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br/>")));
        const QJsonArray fields = card.value(QStringLiteral("fields")).toArray();
        const int n = qMin(fields.size(), 20);
        for (int i = 0; i < n; ++i) {
            const QJsonObject fo = fields.at(i).toObject();
            const QString label = fo.value(QStringLiteral("label")).toString().left(40);
            const QString value = fo.value(QStringLiteral("value")).toString().left(200);
            out += div(QString(),
                       QStringLiteral("<span style=\"color:%1;\">%2：</span><span style=\"color:%3;\">%4</span>")
                           .arg(dim, label.toHtmlEscaped(), body, value.toHtmlEscaped()));
        }
        const QJsonArray actions = card.value(QStringLiteral("actions")).toArray();
        if (!actions.isEmpty()) {
            QString row = QStringLiteral("<span style=\"color:%1;\">按钮：</span>").arg(dim);
            for (const QJsonValue &av : actions) {
                const QJsonObject ao = av.toObject();
                const QString l = ao.value(QStringLiteral("label")).toString().left(24);
                if (l.isEmpty()) continue;
                const bool done = doneActions.contains(ao.value(QStringLiteral("id")).toString());
                row += QStringLiteral("<span style=\"color:%1;\">[%2%3]</span> ")
                           .arg(done ? ok : body, done ? QStringLiteral("✓ ") : QString(), l.toHtmlEscaped());
            }
            out += div(QString(), row.trimmed());
        }
        const QJsonObject form = card.value(QStringLiteral("form")).toObject();
        const QJsonArray ff = form.value(QStringLiteral("fields")).toArray();
        if (!ff.isEmpty()) {
            QString row = QStringLiteral("<span style=\"color:%1;\">表单：</span><span style=\"color:%2;\">").arg(dim, body);
            bool first = true;
            for (int i = 0; i < qMin(ff.size(), 8); ++i) {
                const QJsonObject fo = ff.at(i).toObject();
                QString l = fo.value(QStringLiteral("label")).toString();
                if (l.isEmpty()) l = fo.value(QStringLiteral("name")).toString();
                if (l.isEmpty()) continue;
                if (!first) row += QStringLiteral("、");
                first = false;
                row += l.left(40).toHtmlEscaped();
            }
            if (!first) {
                row += QStringLiteral("</span>");
                if (doneActions.contains(form.value(QStringLiteral("submitAction")).toString(QStringLiteral("submit"))))
                    row += QStringLiteral("<span style=\"color:%1;\">（✓ 已提交）</span>").arg(ok);
                out += div(QString(), row);
            }
        }
    }
    if (!decor.isEmpty()) {
        const QJsonObject fold = decor.value(QStringLiteral("fold")).toObject();
        if (!fold.isEmpty()) {
            const QString title = fold.value(QStringLiteral("title")).toString().trimmed().left(80);
            const QString text = fold.value(QStringLiteral("text")).toString().trimmed().left(4000);
            if (!title.isEmpty() || !text.isEmpty()) {
                const QString shown = title.isEmpty() ? QStringLiteral("详情") : title;
                if (foldExpanded) {
                    out += div(QStringLiteral("color:%1;").arg(accent),
                               QStringLiteral("▾ %1（点击收起）").arg(shown.toHtmlEscaped()));
                    for (const QString &line : text.split(QLatin1Char('\n')))
                        out += div(QStringLiteral("color:%1;").arg(body),
                                   QStringLiteral("│ %1").arg(line.toHtmlEscaped()));
                } else {
                    out += div(QStringLiteral("color:%1;").arg(accent),
                               QStringLiteral("▸ %1（点击展开）").arg(shown.toHtmlEscaped()));
                }
            }
        }
        const QJsonObject lp = decor.value(QStringLiteral("linkPreview")).toObject();
        if (!lp.isEmpty()) {
            const QString title = lp.value(QStringLiteral("title")).toString().trimmed().left(120);
            const QString desc = lp.value(QStringLiteral("description")).toString().trimmed().left(300);
            const QString url = lp.value(QStringLiteral("url")).toString().trimmed().left(500);
            if (!title.isEmpty() || !url.isEmpty()) {
                out += div(QStringLiteral("color:%1;").arg(accent),
                           QStringLiteral("[链接] %1").arg(title.toHtmlEscaped()));
                if (!desc.isEmpty())
                    out += div(QStringLiteral("color:%1;").arg(dim), QStringLiteral("  %1").arg(desc.toHtmlEscaped()));
                if (!url.isEmpty())
                    out += div(QStringLiteral("color:%1;").arg(dim), QStringLiteral("  %1").arg(url.toHtmlEscaped()));
            }
        }
    }
    return out;
}

QFont extraFontFor(const QFont &base)
{
    QFont f = base;
    f.setPointSizeF(qMax(8.0, base.pointSizeF() - 0.5));
    return f;
}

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

    // 只读卡片 / 渲染装饰：独立带框文本块（不再拼进 TextRole）
    const QJsonObject card = index.data(MessageModel::CardRole).toJsonObject();
    const QJsonObject decor = index.data(MessageModel::DecorRole).toJsonObject();
    const QColor extraBodyColor = L.mine ? Theme::instance().colors().bubbleMineText
                                          : Theme::instance().colors().bubbleOtherText;
    const QString extraHtmlStr = extraHtml(card, decor, index.data(MessageModel::FoldExpandedRole).toBool(),
                                           index.data(MessageModel::CardDoneRole).toStringList(), extraBodyColor);
    QSizeF extraSize;
    if (!extraHtmlStr.isEmpty()) {
        QTextDocument edoc;
        edoc.setDefaultFont(extraFontFor(bodyFont));
        edoc.setDocumentMargin(0);
        edoc.setHtml(extraHtmlStr);
        edoc.setTextWidth(-1);
        const qreal ew = qBound<qreal>(120.0, edoc.idealWidth(), qMin<qreal>(maxTextW, 320.0));
        edoc.setTextWidth(ew);
        extraSize = QSizeF(ew, edoc.size().height());
        L.hasExtra = true;
        L.extraSize = extraSize;
    }

    const qreal contentW = qMax(textSize.width(), L.hasExtra ? extraSize.width() + kCardPad * 2 : 0.0);
    const qreal bubbleW = qMax<qreal>(kMinBubbleWidth, contentW + kPadX * 2);
    const qreal bubbleH = textSize.height()
                        + (L.hasExtra ? kCardGap + extraSize.height() + kCardPad * 2 : 0.0)
                        + kPadY * 2;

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
    if (L.hasExtra) {
        L.extraBox = QRectF(L.bubble.left() + kPadX, L.text.bottom() + kCardGap,
                            extraSize.width() + kCardPad * 2, extraSize.height() + kCardPad * 2);
        L.extraText = QRectF(L.extraBox.left() + kCardPad, L.extraBox.top() + kCardPad,
                             extraSize.width(), extraSize.height());
    }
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

    // ---- 只读卡片 / 渲染装饰（带框块）----
    if (L.hasExtra) {
        const QJsonObject eCard = index.data(MessageModel::CardRole).toJsonObject();
        const QJsonObject eDecor = index.data(MessageModel::DecorRole).toJsonObject();
        const QString eHtml = extraHtml(eCard, eDecor, index.data(MessageModel::FoldExpandedRole).toBool(),
                                        index.data(MessageModel::CardDoneRole).toStringList(), bodyColor);
        QFont eFont = option.font;
        eFont.setPointSizeF(qMax(8.0, option.font.pointSizeF() - 0.5));
        QTextDocument edoc;
        edoc.setDefaultFont(eFont);
        edoc.setDocumentMargin(0);
        edoc.setHtml(eHtml);
        edoc.setTextWidth(L.extraSize.width());

        painter->save();
        QPen boxPen(c.accent);
        boxPen.setWidthF(1.0);
        painter->setPen(boxPen);
        painter->setBrush(Qt::NoBrush);
        painter->drawRoundedRect(L.extraBox, 6.0, 6.0);
        painter->translate(L.extraText.topLeft());
        QAbstractTextDocumentLayout::PaintContext ectx;
        ectx.palette.setColor(QPalette::Text, bodyColor);
        ectx.clip = QRectF(0, 0, L.extraSize.width(), L.extraSize.height());
        edoc.documentLayout()->draw(painter, ectx);
        painter->restore();
    }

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
