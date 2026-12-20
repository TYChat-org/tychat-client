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

    std::printf("[card] 通过 %d 项，失败 %d 项（只读卡片 body.card → Message.card → MessageModel 文本卡片块）\n", g_pass, g_fail);
    return g_fail;
}
