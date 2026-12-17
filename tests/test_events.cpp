// 事件发布点测试：AppReady（粘性）/ ConvOpened / ChatMessageAcked / FileUploaded / ThemeChanged。

#include <QApplication>
#include <QCoreApplication>
#include <QEventLoop>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QListWidget>
#include <QMetaObject>
#include <QString>

#include <cstdio>

#include "core/FileClient.h"
#include "core/NetClient.h"
#include "core/PluginManager.h"
#include "core/SessionStore.h"
#include "plugin-api.h"
#include "ui/MainWindow.h"
#include "ui/Theme.h"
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

static void pumpEvents()
{
    for (int i = 0; i < 5; ++i) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    }
}

// EventBus 粘性语义：已订阅者照常收到；晚订阅者补收一次；非粘性不补发。
static void testStickyEventBus()
{
    xpr::EventBus bus;
    int early = 0;
    int late = 0;
    QObject::connect(&bus, &xpr::EventBus::deliver,
                     [&](const QString &pluginId, const QString &topic, const QJsonObject &) {
                         if (topic != QLatin1String("AppReady")) return;
                         if (pluginId == QLatin1String("early")) ++early;
                         if (pluginId == QLatin1String("late")) ++late;
                     });

    bus.subscribe(QStringLiteral("early"), {QStringLiteral("AppReady")});
    bus.publishSticky(QStringLiteral("AppReady"), QJsonObject());
    bus.flushNow();
    CHECK_EQ(early, 1);
    CHECK_EQ(late, 0);

    bus.subscribe(QStringLiteral("late"), {QStringLiteral("AppReady")});
    bus.flushNow();
    CHECK_EQ(early, 1); // 已订阅者不重复
    CHECK_EQ(late, 1);  // 晚订阅者补收一次
    CHECK(bus.hasSticky(QStringLiteral("AppReady")));

    xpr::EventBus plain;
    int n = 0;
    QObject::connect(&plain, &xpr::EventBus::deliver,
                     [&](const QString &, const QString &, const QJsonObject &) { ++n; });
    plain.publish(QStringLiteral("ThemeChanged"), QJsonObject()); // 无订阅者：丢弃
    plain.subscribe(QStringLiteral("late"), {QStringLiteral("ThemeChanged")});
    plain.flushNow();
    CHECK_EQ(n, 0);
    CHECK(!plain.hasSticky(QStringLiteral("ThemeChanged")));
}

int runEventTests()
{
    testStickyEventBus();

    MainWindow win;
    auto *pm = win.findChild<PluginManager *>();
    auto *store = win.findChild<SessionStore *>();
    auto *net = win.findChild<NetClient *>();
    auto *files = win.findChild<FileClient *>();
    auto *bus = pm ? pm->findChild<xpr::EventBus *>() : nullptr;

    CHECK(pm != nullptr);
    CHECK(store != nullptr);
    CHECK(net != nullptr);
    CHECK(files != nullptr);
    CHECK(bus != nullptr);

    if (pm && store && net && files && bus) {
        const QString probe = QStringLiteral("events-probe");
        QHash<QString, QList<QJsonObject>> seen;
        QObject::connect(bus, &xpr::EventBus::deliver, &win,
                         [&](const QString &pluginId, const QString &topic,
                             const QJsonObject &payload) {
                             if (pluginId == probe) seen[topic].append(payload);
                         });

        bus->subscribe(probe,
                       {QString::fromLatin1(xpr::events::kAppReady),
                        QString::fromLatin1(xpr::events::kConvOpened),
                        QString::fromLatin1(xpr::events::kMessageAcked),
                        QString::fromLatin1(xpr::events::kFileUploaded),
                        QString::fromLatin1(xpr::events::kThemeChanged)});

        // AppReady 在 MainWindow 构造末尾粘性发布；订阅晚于构造 → 补收一次，payload 为空对象。
        pumpEvents();
        const QList<QJsonObject> ready = seen.value(QStringLiteral("AppReady"));
        CHECK_EQ(ready.size(), 1);
        CHECK_EQ(ready.value(0).size(), 0);

        // ChatMessageAcked：服务端 ack 信号 → {id, seq}
        CHECK(QMetaObject::invokeMethod(net, "messageAcked", Qt::DirectConnection,
                                        Q_ARG(QString, QStringLiteral("local-1")),
                                        Q_ARG(qint64, 42)));
        pumpEvents();
        const QList<QJsonObject> acks = seen.value(QStringLiteral("ChatMessageAcked"));
        CHECK_EQ(acks.size(), 1);
        CHECK_EQ(acks.value(0).value(QStringLiteral("id")).toString(),
                 QStringLiteral("local-1"));
        CHECK_EQ(acks.value(0).value(QStringLiteral("seq")).toInteger(), qint64(42));

        // FileUploaded：上传完成 meta → 投影 file {name,size,sha256}
        QJsonObject meta;
        meta.insert(QStringLiteral("id"), QStringLiteral("f-1"));
        meta.insert(QStringLiteral("name"), QStringLiteral("a.txt"));
        meta.insert(QStringLiteral("size"), 3);
        meta.insert(QStringLiteral("sha256"), QStringLiteral("abc123"));
        meta.insert(QStringLiteral("mime"), QStringLiteral("text/plain"));
        CHECK(QMetaObject::invokeMethod(files, "uploadFinished", Qt::DirectConnection,
                                        Q_ARG(QJsonObject, meta)));
        pumpEvents();
        const QList<QJsonObject> ups = seen.value(QStringLiteral("FileUploaded"));
        CHECK_EQ(ups.size(), 1);
        const QJsonObject file = ups.value(0).value(QStringLiteral("file")).toObject();
        CHECK_EQ(file.value(QStringLiteral("name")).toString(), QStringLiteral("a.txt"));
        CHECK_EQ(file.value(QStringLiteral("size")).toInteger(), qint64(3));
        CHECK_EQ(file.value(QStringLiteral("sha256")).toString(), QStringLiteral("abc123"));
        CHECK_EQ(file.size(), 3);

        // ThemeChanged：强制切深色拿到 dark，恢复后拿到 light
        Theme::instance().setForcedDark(true);
        pumpEvents();
        QList<QJsonObject> themes = seen.value(QStringLiteral("ThemeChanged"));
        CHECK(themes.size() >= 1);
        CHECK_EQ(themes.value(themes.size() - 1).value(QStringLiteral("mode")).toString(),
                 QStringLiteral("dark"));
        Theme::instance().clearForced();
        pumpEvents();
        themes = seen.value(QStringLiteral("ThemeChanged"));
        CHECK(themes.size() >= 2);
        CHECK_EQ(themes.value(themes.size() - 1).value(QStringLiteral("mode")).toString(),
                 QStringLiteral("light"));

        // ConvOpened：选中一个会话并点击 → {conversationId}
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
            pumpEvents();
        }
        const QList<QJsonObject> opened = seen.value(QStringLiteral("ConvOpened"));
        CHECK_EQ(opened.size(), 1);
        CHECK_EQ(opened.value(0).value(QStringLiteral("conversationId")).toString(),
                 QStringLiteral("#events-probe"));
        CHECK_EQ(opened.value(0).size(), 1);

        bus->unsubscribe(probe);
    }

    std::printf("[events] 通过 %d 项，失败 %d 项\n", g_pass, g_fail);
    return g_fail;
}
