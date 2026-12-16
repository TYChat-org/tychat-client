// M3 测试：面板渲染器注册表、kv 渲染器。

#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>

#include <cstdio>

#include "core/PluginManager.h"
#include "ui/KvPanelWidget.h"
#include "ui/PanelRendererRegistry.h"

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

// ---------------------------------------------------------------------------
// PanelRendererRegistry
// ---------------------------------------------------------------------------

static void testRegistryUnknownReturnsNull()
{
    PanelRendererRegistry reg;

    PluginPanel panel;
    panel.type = QStringLiteral("builtin.manager");

    CHECK(!reg.has(QStringLiteral("builtin.manager")));
    CHECK(reg.create(PluginInfo(), panel, nullptr) == nullptr);
}

static void testRegistryCreateDispatches()
{
    PanelRendererRegistry reg;
    int calls = 0;

    reg.registerFactory(QStringLiteral("html"), [&calls](const PluginInfo &, const PluginPanel &,
                                                       QWidget *parent) -> QWidget * {
        ++calls;
        return new QLabel(QStringLiteral("html"), parent);
    });

    CHECK(reg.has(QStringLiteral("html")));
    CHECK(reg.renderers().contains(QStringLiteral("html")));

    PluginPanel panel;
    panel.type = QStringLiteral("html");

    QWidget *w = reg.create(PluginInfo(), panel, nullptr);
    CHECK(w != nullptr);
    CHECK_EQ(calls, 1);
    delete w;

    // 未注册的名字仍然返回空，且不会调用任何工厂
    PluginPanel unknown;
    unknown.type = QStringLiteral("does.not.exist");
    CHECK(reg.create(PluginInfo(), unknown, nullptr) == nullptr);
    CHECK_EQ(calls, 1);
}

static void testRegistryRejectsEmpty()
{
    PanelRendererRegistry reg;
    reg.registerFactory(QString(), [](const PluginInfo &, const PluginPanel &, QWidget *) -> QWidget * {
        return nullptr;
    });
    reg.registerFactory(QStringLiteral("x"), PanelFactory()); // 空工厂

    CHECK(!reg.has(QString()));
    CHECK(reg.renderers().isEmpty());
}

// ---------------------------------------------------------------------------
// KvPanelWidget
// ---------------------------------------------------------------------------

static void testKvPanelRendersRows()
{
    KvPanelWidget widget(QStringLiteral("p"), QStringLiteral("panel"), nullptr);

    QJsonObject row1;
    row1.insert(QStringLiteral("label"), QStringLiteral("监听端口"));
    row1.insert(QStringLiteral("value"), QStringLiteral("8418"));
    row1.insert(QStringLiteral("level"), QStringLiteral("ok"));

    QJsonObject row2;
    row2.insert(QStringLiteral("label"), QStringLiteral("连接数"));
    row2.insert(QStringLiteral("value"), QStringLiteral("3"));
    row2.insert(QStringLiteral("level"), QStringLiteral("info"));

    QJsonArray rows;
    rows.append(row1);
    rows.append(row2);

    widget.setRows(rows);
    CHECK_EQ(widget.rowCount(), 2);

    widget.setRows(QJsonArray());
    CHECK_EQ(widget.rowCount(), 0);
}

int runM3Tests()
{
    testRegistryUnknownReturnsNull();
    testRegistryCreateDispatches();
    testRegistryRejectsEmpty();
    testKvPanelRendersRows();

    std::printf("[m3] 通过 %d 项，失败 %d 项\n", g_pass, g_fail);
    return g_fail;
}
