#pragma once

#include <QColor>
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

/**
 * 主题管理：跟随系统深浅色，变化时广播 changed()。
 *
 * Qt 6.5+ 提供 QStyleHints::colorScheme()，Windows 11/10 的
 * 「应用模式」切换会触发 colorSchemeChanged。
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

    /** 测试专用：强制指定深浅色，传 nullopt 恢复跟随系统 */
    void setForcedDark(bool dark);
    void clearForced();

signals:
    void changed();

private:
    Theme();
    void rebuild();
    static ThemeColors lightColors();
    static ThemeColors darkColors();

    bool m_dark = false;
    bool m_forced = false;
    ThemeColors m_colors;
};

} // namespace tychat
