// 只读消息卡片（P2 §4.1 最小版）：env.body.card → Message.card → MessageModel 文本卡片块。

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QModelIndex>
#include <QImage>
#include <QPainter>
#include <QStyleOptionViewItem>
#include "ui/MessageBubbleDelegate.h"
#include <cstdio>

#include "core/Envelope.h"
#include "core/SessionStore.h"
#include "ui/MessageModel.h"

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond)                                                             \
    do {                                                                        \
        if (cond) { ++g_pass; }                                                 \
        else {                                                                  \
            ++g_fail;                                                           \
            std::fprintf(stderr, "FAIL  card line %d : %s\n", __LINE__, #cond); \
        }                                                                       \
    } while (0)

int runCardTests()
{
    const QByteArray json = R"JSON({"id":"m-card-1","type":"MSG","ts":1700000000000,"seq":5,"from":"system","to":"#general",
      "body":{"kind":"text","text":"卡片正文","card":{"title":"构建结果","body":"全部通过","fields":[
        {"label":"耗时","value":"3.2s"},{"label":"状态","value":"成功"}]}}})JSON";
    bool ok = false;
    const tychat::Envelope env = tychat::Envelope::fromJson(QJsonDocument::fromJson(json).object(), &ok);
    CHECK(ok);
    const tychat::Message m = tychat::Message::fromEnvelope(env, QStringLiteral("u_me"));
    CHECK(m.text == QStringLiteral("卡片正文"));
    CHECK(m.card.value(QStringLiteral("title")).toString() == QStringLiteral("构建结果"));
    CHECK(m.card.value(QStringLiteral("body")).toString() == QStringLiteral("全部通过"));
    CHECK(m.card.value(QStringLiteral("fields")).toArray().size() == 2);
    CHECK(m.card.value(QStringLiteral("fields")).toArray().at(0).toObject().value(QStringLiteral("label")).toString() == QStringLiteral("耗时"));

    tychat::MessageModel model;
    model.setMessages({m});
    CHECK(model.rowCount() == 1);
    const QModelIndex idx = model.index(0, 0);
    // 专属绘制：TextRole 保持纯文本，卡片由 delegate 用 CardRole 画成带框块
    CHECK(model.data(idx, tychat::MessageModel::TextRole).toString() == QStringLiteral("卡片正文"));
    CHECK(model.data(idx, tychat::MessageModel::CardRole).toJsonObject().value(QStringLiteral("title")).toString() == QStringLiteral("构建结果"));
    {
        tychat::Message plain;
        plain.id = QStringLiteral("m-plain2");
        plain.text = QStringLiteral("卡片正文");
        tychat::MessageModel mmPlain;
        mmPlain.setMessages({plain});
        tychat::MessageBubbleDelegate del;
        QStyleOptionViewItem opt;
        opt.rect = QRect(0, 0, 600, 400);
        opt.font = QFont();
        const int hPlain = del.sizeHint(opt, mmPlain.index(0, 0)).height();
        const int hCard = del.sizeHint(opt, idx).height();
        CHECK(hCard > hPlain);
        QImage img(600, hCard + 20, QImage::Format_ARGB32);
        img.fill(Qt::white);
        QPainter pnt(&img);
        del.paint(&pnt, opt, idx);
        pnt.end();
        CHECK(!img.isNull());
    }

    // 无 card：文本保持原样、card 为空
    {
        tychat::Envelope e2;
        e2.id = QStringLiteral("m-plain");
        e2.body = QJsonObject{{QStringLiteral("kind"), QStringLiteral("text")}, {QStringLiteral("text"), QStringLiteral("纯文本")}};
        const tychat::Message pm = tychat::Message::fromEnvelope(e2, QStringLiteral("u_me"));
        CHECK(pm.card.isEmpty());
        tychat::MessageModel mm;
        mm.setMessages({pm});
        CHECK(mm.data(mm.index(0, 0), tychat::MessageModel::TextRole).toString() == QStringLiteral("纯文本"));
    }

    // 上限：fields 只取前 20；value 截断 200；title 120
    {
        QJsonObject big;
        big.insert(QStringLiteral("title"), QString(200, QLatin1Char('T')));
        QJsonArray fields;
        for (int i = 0; i < 25; ++i) {
            QJsonObject fo;
            fo.insert(QStringLiteral("label"), QStringLiteral("L%1").arg(i));
            fo.insert(QStringLiteral("value"), i == 0 ? QString(300, QLatin1Char('x')) : QStringLiteral("v%1").arg(i));
            fields.append(fo);
        }
        big.insert(QStringLiteral("fields"), fields);
        tychat::Message m2;
        m2.id = QStringLiteral("m2");
        m2.text = QStringLiteral("t");
        m2.card = big;
        tychat::MessageModel mm;
        mm.setMessages({m2});
        CHECK(mm.data(mm.index(0, 0), tychat::MessageModel::TextRole).toString() == QStringLiteral("t"));
        // 大字段上限的截断在 delegate 的 extraPlainText 中按同一上限处理；这里验证 sizeHint 正常
        tychat::MessageBubbleDelegate del;
        QStyleOptionViewItem opt;
        opt.rect = QRect(0, 0, 600, 400);
        opt.font = QFont();
        CHECK(del.sizeHint(opt, mm.index(0, 0)).height() > 0);
    }

    // ---- body.decor（角标/折叠块/链接预览）----
    {
        const QByteArray j = R"JSON({"id":"m-dec-1","type":"MSG","ts":1700000000000,"seq":6,"from":"system","to":"#general",
          "body":{"kind":"text","text":"正文","decor":{
            "badges":[{"text":"已翻译"},{"text":"重要"}],
            "fold":{"title":"展开详情","text":"隐藏的细节"},
            "linkPreview":{"url":"https://example.com/a","title":"示例链接","description":"链接说明"}}}})JSON";
        bool ok2 = false;
        const tychat::Envelope e = tychat::Envelope::fromJson(QJsonDocument::fromJson(j).object(), &ok2);
        CHECK(ok2);
        const tychat::Message m = tychat::Message::fromEnvelope(e, QStringLiteral("u_me"));
        CHECK(m.decor.value(QStringLiteral("badges")).toArray().size() == 2);
        tychat::MessageModel mm;
        mm.setMessages({m});
        const QModelIndex i = mm.index(0, 0);
        const QString meta = mm.data(i, tychat::MessageModel::MetaRole).toString();
        CHECK(meta.contains(QStringLiteral("[已翻译]")));
        CHECK(meta.contains(QStringLiteral("[重要]")));
        CHECK(mm.data(i, tychat::MessageModel::TextRole).toString() == QStringLiteral("正文"));
        CHECK(mm.data(i, tychat::MessageModel::DecorRole).toJsonObject().value(QStringLiteral("fold")).toObject()
                  .value(QStringLiteral("title")).toString() == QStringLiteral("展开详情"));
        // 装饰块由 delegate 专属绘制：带装饰的 sizeHint 应高于同文本无装饰的
        tychat::Message mPlain;
        mPlain.id = QStringLiteral("m-dec-plain");
        mPlain.text = QStringLiteral("正文");
        tychat::MessageModel mmPlain;
        mmPlain.setMessages({mPlain});
        tychat::MessageBubbleDelegate del;
        QStyleOptionViewItem opt;
        opt.rect = QRect(0, 0, 600, 400);
        opt.font = QFont();
        CHECK(del.sizeHint(opt, i).height() > del.sizeHint(opt, mmPlain.index(0, 0)).height());
    }

    // 装饰上限：badges 只取 4 个（text 24）；fold title 80；link title 120 / desc 300 / url 500
    {
        QJsonObject decor;
        QJsonArray badges;
        for (int i = 0; i < 6; ++i) badges.append(QJsonObject{{QStringLiteral("text"), QStringLiteral("b%1").arg(i) + QString(40, QLatin1Char('x'))}});
        decor.insert(QStringLiteral("badges"), badges);
        QJsonObject fold;
        fold.insert(QStringLiteral("title"), QString(120, QLatin1Char('F')));
        fold.insert(QStringLiteral("text"), QStringLiteral("细节"));
        decor.insert(QStringLiteral("fold"), fold);
        QJsonObject lp;
        lp.insert(QStringLiteral("url"), QString(600, QLatin1Char('u')));
        lp.insert(QStringLiteral("title"), QString(200, QLatin1Char('L')));
        lp.insert(QStringLiteral("description"), QString(400, QLatin1Char('d')));
        decor.insert(QStringLiteral("linkPreview"), lp);
        tychat::Message m2;
        m2.id = QStringLiteral("m-dec-2");
        m2.text = QStringLiteral("t");
        m2.decor = decor;
        tychat::MessageModel mm;
        mm.setMessages({m2});
        const QModelIndex i = mm.index(0, 0);
        const QString meta = mm.data(i, tychat::MessageModel::MetaRole).toString();
        CHECK(meta.contains(QStringLiteral("[b0")));
        CHECK(meta.contains(QStringLiteral("[b3")));
        CHECK(!meta.contains(QStringLiteral("[b4")));
        // 截断后的呈现不再拼进 TextRole（纯文本），由 delegate 布局/绘制按同一上限截断
        CHECK(mm.data(i, tychat::MessageModel::TextRole).toString() == QStringLiteral("t"));
    }

    // ---- 交互式卡片：actions / form（Kernel 调用见 test_plugin.cpp::testMessageActions）----
    {
        const QByteArray j = R"JSON({"id":"m-act-1","type":"MSG","ts":1700000000000,"seq":7,"from":"system","to":"#general",
          "body":{"kind":"text","text":"审批请求","card":{"title":"审批请求","plugin":"myapi","actions":[{"id":"approve","label":"批准"},{"id":"reject","label":"拒绝"}],
            "form":{"fields":[{"name":"reason","label":"原因","type":"text","required":true},{"name":"env","label":"环境","type":"select","options":[{"value":"prod","label":"生产"}]},{"name":"force","label":"强制","type":"checkbox"}],"submitLabel":"提交","submitAction":"submit"}}}})JSON";
        bool ok3 = false;
        const tychat::Envelope e = tychat::Envelope::fromJson(QJsonDocument::fromJson(j).object(), &ok3);
        CHECK(ok3);
        const tychat::Message m = tychat::Message::fromEnvelope(e, QStringLiteral("u_me"));
        CHECK(m.card.value(QStringLiteral("plugin")).toString() == QStringLiteral("myapi"));
        CHECK(m.card.value(QStringLiteral("actions")).toArray().size() == 2);
        CHECK(m.card.value(QStringLiteral("form")).toObject().value(QStringLiteral("fields")).toArray().size() == 3);
        tychat::MessageModel mm;
        mm.setMessages({m});
        const QModelIndex i = mm.index(0, 0);
        CHECK(mm.data(i, tychat::MessageModel::TextRole).toString() == QStringLiteral("审批请求"));
        tychat::MessageBubbleDelegate del;
        QStyleOptionViewItem opt;
        opt.rect = QRect(0, 0, 600, 400);
        opt.font = QFont();
        CHECK(del.sizeHint(opt, i).height() > 0);
        QImage img(600, del.sizeHint(opt, i).height() + 20, QImage::Format_ARGB32);
        img.fill(Qt::white);
        QPainter pnt(&img);
        del.paint(&pnt, opt, i);
        pnt.end();
        CHECK(!img.isNull());
    }

    // ---- 折叠块展开状态（点击消息切换；delegate 高度随状态变化）----
    {
        tychat::Message fm;
        fm.id = QStringLiteral("m-fold-1");
        fm.text = QStringLiteral("带折叠的消息");
        QJsonObject fold;
        fold.insert(QStringLiteral("title"), QStringLiteral("展开详情"));
        fold.insert(QStringLiteral("text"), QStringLiteral("隐藏的细节\n第二行"));
        fm.decor = QJsonObject{{QStringLiteral("fold"), fold}};
        tychat::MessageModel mm;
        mm.setMessages({fm});
        CHECK(mm.isFoldExpanded(0) == false);
        CHECK(mm.data(mm.index(0, 0), tychat::MessageModel::FoldExpandedRole).toBool() == false);
        tychat::MessageBubbleDelegate del;
        QStyleOptionViewItem opt;
        opt.rect = QRect(0, 0, 600, 400);
        opt.font = QFont();
        const int hFold = del.sizeHint(opt, mm.index(0, 0)).height();
        mm.toggleFold(0);
        CHECK(mm.isFoldExpanded(0) == true);
        CHECK(mm.data(mm.index(0, 0), tychat::MessageModel::FoldExpandedRole).toBool() == true);
        const int hExpand = del.sizeHint(opt, mm.index(0, 0)).height();
        CHECK(hExpand > hFold); // 展开态比折叠态更高（多了折叠正文）
        mm.toggleFold(0);
        CHECK(mm.isFoldExpanded(0) == false);
        CHECK(del.sizeHint(opt, mm.index(0, 0)).height() == hFold);
        // 重置模型清空展开状态
        mm.toggleFold(0);
        mm.setMessages({fm});
        CHECK(mm.isFoldExpanded(0) == false);
    }

    // ---- 卡片动作已处理状态（本地回填）----
    {
        tychat::Message am;
        am.id = QStringLiteral("m-act-done-1");
        am.text = QStringLiteral("审批");
        QJsonObject card;
        card.insert(QStringLiteral("title"), QStringLiteral("审批"));
        card.insert(QStringLiteral("plugin"), QStringLiteral("myapi"));
        QJsonArray acts;
        acts.append(QJsonObject{{QStringLiteral("id"), QStringLiteral("approve")}, {QStringLiteral("label"), QStringLiteral("批准")}});
        acts.append(QJsonObject{{QStringLiteral("id"), QStringLiteral("reject")}, {QStringLiteral("label"), QStringLiteral("拒绝")}});
        card.insert(QStringLiteral("actions"), acts);
        QJsonObject form;
        form.insert(QStringLiteral("submitAction"), QStringLiteral("submit"));
        form.insert(QStringLiteral("fields"), QJsonArray{ QJsonObject{{QStringLiteral("name"), QStringLiteral("reason")}, {QStringLiteral("label"), QStringLiteral("原因")}, {QStringLiteral("type"), QStringLiteral("text")}} });
        card.insert(QStringLiteral("form"), form);
        am.card = card;
        tychat::MessageModel mm;
        mm.setMessages({am});
        CHECK(mm.cardDoneActions(0).isEmpty());
        CHECK(mm.data(mm.index(0, 0), tychat::MessageModel::CardDoneRole).toStringList().isEmpty());
        mm.markCardActionDone(0, QStringLiteral("approve"));
        CHECK(mm.cardDoneActions(0).contains(QStringLiteral("approve")));
        CHECK(mm.data(mm.index(0, 0), tychat::MessageModel::CardDoneRole).toStringList().contains(QStringLiteral("approve")));
        mm.markCardActionDone(0, QStringLiteral("approve")); // 幂等
        CHECK(mm.cardDoneActions(0).count(QStringLiteral("approve")) == 1);
        mm.markCardActionDone(0, QStringLiteral("submit"));
        CHECK(mm.cardDoneActions(0).contains(QStringLiteral("submit")));
        tychat::MessageBubbleDelegate del;
        QStyleOptionViewItem opt;
        opt.rect = QRect(0, 0, 600, 400);
        opt.font = QFont();
        CHECK(del.sizeHint(opt, mm.index(0, 0)).height() > 0);
        mm.markCardActionDone(99, QStringLiteral("x")); // 越界忽略
        CHECK(mm.cardDoneActions(99).isEmpty());
        mm.setMessages({am}); // 重置模型清空本地状态
        CHECK(mm.cardDoneActions(0).isEmpty());
    }

    std::printf("[card] 通过 %d 项，失败 %d 项（只读卡片 body.card → Message.card → MessageModel 文本卡片块）\n", g_pass, g_fail);
    return g_fail;
}
