// 主题贡献（P2 / v2 themes）：Theme 插件主题选择、颜色覆盖、回退默认。

#include <QColor>
#include <QCoreApplication>
#include <QStringList>
#include <cstdio>

#include "ui/Theme.h"

static int g_theme_pass = 0;
static int g_theme_fail = 0;

#define CHECK(cond)                                                                   \
    do {                                                                              \
        if (cond) { ++g_theme_pass; }                                                 \
        else {                                                                        \
            ++g_theme_fail;                                                           \
            std::fprintf(stderr, "FAIL  theme line %d : %s\n", __LINE__, #cond);     \
        }                                                                             \
    } while (0)

int runThemeTests()
{
    tychat::Theme &th = tychat::Theme::instance();
    th.setPluginThemes({});
    th.setSelectedTheme(QStringLiteral("default"));

    tychat::ThemeEntry e1;
    e1.key = QStringLiteral("plugin:p1:night");
    e1.label = QStringLiteral("夜空（p1）");
    e1.baseDark = false;
    e1.colors.insert(QStringLiteral("windowBg"), QStringLiteral("#112233"));
    e1.colors.insert(QStringLiteral("accent"), QStringLiteral("#445566"));
    tychat::ThemeEntry e2;
    e2.key = QStringLiteral("plugin:p2:ocean");
    e2.label = QStringLiteral("海洋（p2）");
    e2.baseDark = true;
    e2.colors.insert(QStringLiteral("bubbleMine"), QStringLiteral("#010203"));

    th.setPluginThemes({e1, e2});
    CHECK(th.pluginThemes().size() == 2);

    // 选择浅色基底的插件主题：覆盖字段生效，其余保持内置浅色
    th.setSelectedTheme(QStringLiteral("plugin:p1:night"));
    CHECK(th.selectedTheme() == QStringLiteral("plugin:p1:night"));
    CHECK(!th.isDark());
    CHECK(th.colors().windowBg == QColor(QStringLiteral("#112233")));
    CHECK(th.colors().accent == QColor(QStringLiteral("#445566")));
    CHECK(th.colors().text == QColor(0x11, 0x18, 0x27)); // 内置浅色 text

    // 选择深色基底主题
    th.setSelectedTheme(QStringLiteral("plugin:p2:ocean"));
    CHECK(th.isDark());
    CHECK(th.colors().bubbleMine == QColor(QStringLiteral("#010203")));
    CHECK(th.colors().windowBg == QColor(0x1e, 0x1f, 0x22)); // 内置深色 windowBg

    // 选中的主题被移除（插件卸载/扫描变化）：回退默认跟随系统
    th.setPluginThemes({e1});
    CHECK(th.colors().bubbleMine != QColor(QStringLiteral("#010203")));
    CHECK(th.selectedTheme() == QStringLiteral("plugin:p2:ocean"));

    // 默认跟随系统、非法 key 不崩
    th.setSelectedTheme(QStringLiteral("default"));
    CHECK(th.selectedTheme() == QStringLiteral("default"));
    th.setSelectedTheme(QStringLiteral("plugin:nope:missing"));
    CHECK(th.selectedTheme() == QStringLiteral("plugin:nope:missing"));

    // 恢复
    th.setSelectedTheme(QStringLiteral("default"));
    th.setPluginThemes({});
    th.clearForced();
    std::printf("[theme] 通过 %d 项，失败 %d 项（contributes.themes 选择/覆盖/回退）\n", g_theme_pass, g_theme_fail);
    return g_theme_fail;
}
