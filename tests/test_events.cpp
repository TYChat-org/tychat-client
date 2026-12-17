// 事件发布点测试：MainWindow 的会话打开发布契约事件 ConvOpened。

#include <QApplication>
#include <QCoreApplication>
#include <QEventLoop>
#include <QJsonObject>
#include <QListWidget>
#include <QMetaObject>
#include <QString>
#include <QList>

#include <cstdio>

#include "core/PluginManager.h"
#include "core/SessionStore.h"
#include "plugin-api.h"
#include "ui/MainWindow.h"
#include "xpr/EventBus.h"

using namespace tychat;

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (cond) {                                                            \
            ++g_pass;                                                          \
        } else {                                                               \
            ++g_fail;                                                          \
            std::fprintf(stderr, "FAIL  line %d : %s\n", __LINE__, #cond);     \
        }                                                                      \
    } while (0)

#define CHECK_EQ(actual, expected)                                             \
    do {                                                                       \
        const auto a_ = (actual);                                              \
        const auto e_ = (expected);                                            \
        if (a_ == e_) {                                                        \
            ++g_pass;                                                          \
        } else {                                                               \
            ++g_fail;                                                          \
            std::fprintf(stderr, "FAIL  line %d : %s != %s\n", __LINE__, #actual, #expected); \
        }                                                                      \
    } while (0)

int runEventTests()
{
    MainWindow win;
    auto *pm = win.findChild<PluginManager *>();
    auto *store = win.findChild<SessionStore *>();
    auto *bus = pm ? pm->findChild<xpr::EventBus *>() : nullptr;

    CHECK(pm != nullptr);
    CHECK(store != nullptr);
    CHECK(bus != nullptr);

    if (pm && store && bus) {
        bus->subscribe(QStringLiteral("events-probe"),
                       {QString::fromLatin1(xpr::events::kConvOpened)});

        QString gotPlugin;
        QString gotTopic;
        QJsonObject gotPayload;
        int delivered = 0;
        QObject::connect(bus, &xpr::EventBus::deliver, &win,
                         [&](const QString &pluginId, const QString &topic,
                             const QJsonObject &payload) {
                             if (pluginId == QLatin1String("events-probe")
                                 && topic == QLatin1String("ConvOpened")) {
                                 gotPlugin = pluginId;
                                 gotTopic = topic;
                                 gotPayload = payload;
                                 ++delivered;
                             }
                         });

        // 造一个会话：ensureConversation 发 conversationAdded，MainWindow 刷新会话列表。
        store->ensureConversation(QStringLiteral("#events-probe"),
                                  QStringLiteral("events-probe"));

        QListWidget *convList = nullptr;
        const QList<QListWidget *> lists = win.findChildren<QListWidget *>();
        for (QListWidget *l : lists) {
            for (int i = 0; i < l->count(); ++i) {
                if (l->item(i)->data(Qt::UserRole).toString()
                    == QLatin1String("#events-probe")) {
                    convList = l;
                    break;
                }
            }
            if (convList) break;
        }
        CHECK(convList != nullptr);

        if (convList) {
            convList->setCurrentRow(0);
            CHECK(QMetaObject::invokeMethod(&win, "onConversationClicked",
                                            Qt::DirectConnection));

            // EventBus 通过 QTimer::singleShot(0) 异步 flush。
            for (int i = 0; i < 20 && delivered == 0; ++i) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
            }
        }

        CHECK_EQ(delivered, 1);
        CHECK_EQ(gotPlugin, QStringLiteral("events-probe"));
        CHECK_EQ(gotTopic, QStringLiteral("ConvOpened"));
        CHECK_EQ(gotPayload.value(QStringLiteral("conversationId")).toString(),
                 QStringLiteral("#events-probe"));
        CHECK_EQ(gotPayload.size(), 1);

        bus->unsubscribe(QStringLiteral("events-probe"));
    }

    std::printf("[events] 通过 %d 项，失败 %d 项\n", g_pass, g_fail);
    return g_fail;
}
