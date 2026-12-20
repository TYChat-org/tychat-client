// 只读消息卡片（P2 §4.1 最小版）：env.body.card → Message.card → MessageModel 文本卡片块。

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QModelIndex>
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
    const QString shown = model.data(idx, tychat::MessageModel::TextRole).toString();
    CHECK(shown.startsWith(QStringLiteral("卡片正文")));
    CHECK(shown.contains(QStringLiteral("构建结果")));
    CHECK(shown.contains(QStringLiteral("全部通过")));
    CHECK(shown.contains(QStringLiteral("耗时")));
    CHECK(shown.contains(QStringLiteral("3.2s")));
    CHECK(shown.contains(QStringLiteral("状态")));
    CHECK(shown.contains(QStringLiteral("成功")));
    CHECK(model.data(idx, tychat::MessageModel::CardRole).toJsonObject().value(QStringLiteral("title")).toString() == QStringLiteral("构建结果"));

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
        const QString shown2 = mm.data(mm.index(0, 0), tychat::MessageModel::TextRole).toString();
        CHECK(shown2.contains(QStringLiteral("L19")));
        CHECK(!shown2.contains(QStringLiteral("L20"))); // 只前 20 项
        CHECK(!shown2.contains(QString(300, QLatin1Char('x')))); // value 截断到 200
        CHECK(!shown2.contains(QString(200, QLatin1Char('T')))); // title 截断到 120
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
        const QString text = mm.data(i, tychat::MessageModel::TextRole).toString();
        CHECK(text.startsWith(QStringLiteral("正文")));
        CHECK(text.contains(QStringLiteral("▸ 展开详情")));
        CHECK(text.contains(QStringLiteral("│ 隐藏的细节")));
        CHECK(text.contains(QStringLiteral("[链接] 示例链接")));
        CHECK(text.contains(QStringLiteral("链接说明")));
        CHECK(text.contains(QStringLiteral("https://example.com/a")));
        CHECK(mm.data(i, tychat::MessageModel::DecorRole).toJsonObject().value(QStringLiteral("fold")).toObject()
                  .value(QStringLiteral("title")).toString() == QStringLiteral("展开详情"));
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
        const QString text = mm.data(i, tychat::MessageModel::TextRole).toString();
        CHECK(!text.contains(QString(120, QLatin1Char('F')))); // title 截断 80
        CHECK(!text.contains(QString(200, QLatin1Char('L')))); // title 截断 120
        CHECK(!text.contains(QString(400, QLatin1Char('d')))); // desc 截断 300
        CHECK(!text.contains(QString(600, QLatin1Char('u')))); // url 截断 500
    }

    std::printf("[card] 通过 %d 项，失败 %d 项（只读卡片 body.card → Message.card → MessageModel 文本卡片块）\n", g_pass, g_fail);
    return g_fail;
}
