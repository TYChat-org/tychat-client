// 气泡渲染测试：把消息气泡画到离屏 pixmap，验证非空白并导出预览图。

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QListView>
#include <QPixmap>
#include <QTimer>

#include <cstdio>

#include "core/SessionStore.h"
#include "ui/MessageBubbleDelegate.h"
#include "ui/MessageModel.h"
#include "ui/Theme.h"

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

static Message mk(const QString &id, const QString &sender, const QString &text, bool mine,
                  qint64 ts, Message::Status st = Message::Status::Sent)
{
    Message m;
    m.id = id;
    m.sender = sender;
    m.text = text;
    m.mine = mine;
    m.ts = ts;
    m.status = st;
    m.seq = mine ? 0 : 1;
    return m;
}

static void testThemeSwitch()
{
    Theme &t = Theme::instance();

    t.setForcedDark(false);
    const QString light = t.styleSheet();
    const QColor lightBg = t.colors().windowBg;

    t.setForcedDark(true);
    const QString dark = t.styleSheet();
    const QColor darkBg = t.colors().windowBg;

    CHECK(light != dark);
    CHECK(lightBg.lightness() > darkBg.lightness());
    CHECK(t.isDark());

    t.clearForced();
    CHECK(light == t.styleSheet() || !t.isDark());
}

int runRenderTests()
{
    QVector<Message> msgs;
    msgs << mk(QStringLiteral("1"), QStringLiteral("张三"), QStringLiteral("今天的会取消了"),
               false, QDateTime::currentMSecsSinceEpoch() - 60000);
    msgs << mk(QStringLiteral("2"), QStringLiteral("李四"),
               QStringLiteral("收到，我把方案整理一下发到群里，顺便把接口文档也更新了，大家有空看一下"),
               false, QDateTime::currentMSecsSinceEpoch() - 30000);
    msgs << mk(QStringLiteral("3"), QStringLiteral("me"), QStringLiteral("好的 👌"),
               true, QDateTime::currentMSecsSinceEpoch() - 10000);
    msgs << mk(QStringLiteral("4"), QStringLiteral("me"), QStringLiteral("这条还在发送中"),
               true, QDateTime::currentMSecsSinceEpoch(), Message::Status::Pending);

    MessageModel model;
    model.setMessages(msgs);
    CHECK_EQ(model.rowCount(), 4);

    CHECK_EQ(model.data(model.index(0), MessageModel::TextRole).toString(),
             QStringLiteral("今天的会取消了"));
    CHECK_EQ(model.data(model.index(2), MessageModel::MineRole).toBool(), true);
    CHECK_EQ(model.data(model.index(0), MessageModel::MineRole).toBool(), false);

    testThemeSwitch();

    MessageBubbleDelegate delegate;
    QListView view;
    view.setModel(&model);
    view.setItemDelegate(&delegate);
    view.setResizeMode(QListView::Adjust);
    view.setUniformItemSizes(false);
    view.setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    view.resize(620, 420);
    view.show();

    // 让视图完成布局
    for (int i = 0; i < 5; ++i) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 30);
    }

    const QPixmap pm = view.grab();
    CHECK(!pm.isNull());
    CHECK(pm.width() > 100);
    CHECK(pm.height() > 100);

    const QImage img = pm.toImage();

    // 统计非纯白像素，确认确实画了东西
    int colored = 0;
    int blueish = 0;
    int grayish = 0;
    for (int y = 0; y < img.height(); ++y) {
        for (int x = 0; x < img.width(); ++x) {
            const QColor c = img.pixelColor(x, y);
            if (c == Qt::white) continue;
            ++colored;
            if (c.blue() > c.red() + 20) ++blueish;       // 自己消息的深蓝气泡
            if (qAbs(c.red() - c.green()) < 12 && qAbs(c.green() - c.blue()) < 12 &&
                c.red() > 220 && c.red() < 250) {
                ++grayish;                                  // 对方消息的浅灰气泡
            }
        }
    }

    CHECK(colored > 2000);
    CHECK(blueish > 200);   // 至少有一块蓝色气泡
    CHECK(grayish > 200);   // 至少有一块灰色气泡

    // 导出预览图，便于人工看一眼。程序位于 build/client/bin，往上两级即 build/
    const QString dir = QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(QStringLiteral("../../tmp"));
    QDir().mkpath(dir);
    const QString out = dir + QStringLiteral("/bubble-preview.png");
    CHECK(img.save(out));

    // ---------------- 深色主题 ----------------
    Theme::instance().setForcedDark(true);
    view.setStyleSheet(Theme::instance().styleSheet());
    view.viewport()->update();
    for (int i = 0; i < 5; ++i) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 30);
    }

    const QPixmap darkPm = view.grab();
    CHECK(!darkPm.isNull());
    const QImage darkImg = darkPm.toImage();

    int darkColored = 0;
    int darkBlueish = 0;
    double lightAvg = 0.0;
    double darkAvg = 0.0;
    int samples = 0;

    for (int y = 0; y < darkImg.height(); y += 3) {
        for (int x = 0; x < darkImg.width(); x += 3) {
            const QColor dc = darkImg.pixelColor(x, y);
            const QColor lc = img.pixelColor(x, y);
            darkAvg += (dc.red() + dc.green() + dc.blue()) / 3.0;
            lightAvg += (lc.red() + lc.green() + lc.blue()) / 3.0;
            samples++;

            if (dc != Qt::white) darkColored++;
            if (dc.blue() > dc.red() + 20) darkBlueish++;
        }
    }
    lightAvg /= qMax(1, samples);
    darkAvg /= qMax(1, samples);

    // 深色整体亮度必须明显低于浅色
    CHECK(darkAvg < lightAvg - 60.0);
    // 左上角应是深色背景而不是白底
    const QColor corner = darkImg.pixelColor(3, 3);
    CHECK(corner.red() < 90 && corner.green() < 90 && corner.blue() < 90);
    // 深色下自己的气泡仍是蓝色系
    CHECK(darkBlueish > 100);
    CHECK(darkColored > 1000);

    const QString darkOut = dir + QStringLiteral("/bubble-preview-dark.png");
    CHECK(darkImg.save(darkOut));

    std::printf("[render] 深色: 平均亮度 浅=%.0f 深=%.0f，蓝色像素 %d，预览 %s\n",
                lightAvg, darkAvg, darkBlueish,
                QFileInfo(darkOut).absoluteFilePath().toUtf8().constData());

    Theme::instance().clearForced();

    std::printf("[render] 非白像素 %d，蓝色 %d，灰色 %d，预览 %s\n", colored, blueish, grayish,
                QFileInfo(out).absoluteFilePath().toUtf8().constData());

    std::printf("[render] 通过 %d 项，失败 %d 项\n", g_pass, g_fail);
    return g_fail;
}
