#pragma once

#include <QColor>
#include <QHash>
#include <QList>
#include <QObject>
#include <QString>

class QWidget;

namespace tychat {

/**
 * 一套主题配色。
 */
struct ThemeColors
{
    QColor windowBg;      // 主背景
    QColor panelBg;       // 侧栏
    QColor inputBg;       // 输入框
    QColor text;          // 主文字
    QColor textDim;       // 次要文字
    QColor border;        // 边框
    QColor accent;        // 强调色
    QColor selectionBg;   // 选中项背景
    QColor selectionText; // 选中项文字
    QColor buttonBg;
    QColor buttonHover;

    QColor bubbleMine;      // 自己气泡
    QColor bubbleMineText;
    QColor bubbleOther;     // 对方气泡
    QColor bubbleOtherText;

    QColor danger;
    QColor online;
    QColor offline;
    QColor avatarText;
};

/** 插件贡献的主题（contributes.themes）：baseDark 决定深/浅基底，colors 为字段名 → "#rrggbb" 覆盖 */
struct ThemeEntry
{
    QString key;   // "plugin:<pluginId>:<themeId>"
    QString label; // 菜单显示文字
    bool baseDark = true;
    QHash<QString, QString> colors;
};

/**
 * 主题管理：默认跟随系统深浅色；支持插件贡献主题（contributes.themes）与手动选择（持久化 ui/themeKey）。
 * 变化时广播 changed()。
 */
class Theme : public QObject
{
    Q_OBJECT

public:
    static Theme &instance();

    /** 当前是否为深色 */
    bool isDark() const { return m_dark; }

    const ThemeColors &colors() const { return m_colors; }

    /** 生成完整 QSS，窗口调用 setStyleSheet(Theme::instance().styleSheet()) */
    QString styleSheet() const;

    /** 把样式应用到某个窗口（不发信号、不递归） */
    void applyTo(QWidget *window) const;

    /** 插件主题列表（扫描/状态变化时由主程序同步；当前选中的主题被移除则回退默认） */
    void setPluginThemes(const QList<ThemeEntry> &themes);
    QList<ThemeEntry> pluginThemes() const { return m_pluginThemes; }

    /** 选择主题：空/"default" = 跟随系统；"plugin:<pluginId>:<themeId>" = 插件主题（持久化 ui/themeKey） */
    void setSelectedTheme(const QString &key);
    QString selectedTheme() const { return m_selected; }

    /** 测试专用：强制指定深浅色，传 false/true 切换；clearForced 恢复跟随系统 */
    void setForcedDark(bool dark);
    void clearForced();

signals:
    void changed();

private:
    Theme();
    void rebuild();
    static ThemeColors lightColors();
    static ThemeColors darkColors();
    static void applyOverride(ThemeColors &c, const QString &field, const QColor &color);

    bool m_dark = false;
    bool m_forced = false;
    ThemeColors m_colors;
    QList<ThemeEntry> m_pluginThemes;
    QString m_selected = QStringLiteral("default");
};

} // namespace tychat
