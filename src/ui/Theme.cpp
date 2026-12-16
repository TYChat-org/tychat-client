#include "ui/Theme.h"

#include <QApplication>
#include <QGuiApplication>
#include <QStyleHints>
#include <QWidget>

namespace tychat {

ThemeColors Theme::lightColors()
{
    ThemeColors c;
    c.windowBg = QColor(0xff, 0xff, 0xff);
    c.panelBg = QColor(0xf7, 0xf8, 0xfa);
    c.inputBg = QColor(0xff, 0xff, 0xff);
    c.text = QColor(0x11, 0x18, 0x27);
    c.textDim = QColor(0x8a, 0x8f, 0x98);
    c.border = QColor(0xdf, 0xe3, 0xe8);
    c.accent = QColor(0x1a, 0x56, 0xdb);
    c.selectionBg = QColor(0xe3, 0xec, 0xfd);
    c.selectionText = QColor(0x1a, 0x56, 0xdb);
    c.buttonBg = QColor(0xf3, 0xf4, 0xf6);
    c.buttonHover = QColor(0xe8, 0xea, 0xed);

    c.bubbleMine = QColor(0x1a, 0x56, 0xdb);
    c.bubbleMineText = QColor(0xff, 0xff, 0xff);
    c.bubbleOther = QColor(0xf2, 0xf3, 0xf5);
    c.bubbleOtherText = QColor(0x11, 0x18, 0x27);

    c.danger = QColor(0xdc, 0x26, 0x26);
    c.online = QColor(0x22, 0xc5, 0x5e);
    c.offline = QColor(0xc7, 0xcb, 0xd1);
    c.avatarText = QColor(0xff, 0xff, 0xff);
    return c;
}

ThemeColors Theme::darkColors()
{
    ThemeColors c;
    c.windowBg = QColor(0x1e, 0x1f, 0x22);
    c.panelBg = QColor(0x2b, 0x2d, 0x31);
    c.inputBg = QColor(0x31, 0x33, 0x38);
    c.text = QColor(0xe3, 0xe5, 0xe8);
    c.textDim = QColor(0x94, 0x9b, 0xa4);
    c.border = QColor(0x3f, 0x41, 0x47);
    c.accent = QColor(0x4c, 0x8d, 0xff);
    c.selectionBg = QColor(0x3a, 0x3d, 0x45);
    c.selectionText = QColor(0xc8, 0xdc, 0xff);
    c.buttonBg = QColor(0x35, 0x37, 0x3c);
    c.buttonHover = QColor(0x41, 0x44, 0x4a);

    c.bubbleMine = QColor(0x3b, 0x6f, 0xe0);
    c.bubbleMineText = QColor(0xff, 0xff, 0xff);
    c.bubbleOther = QColor(0x38, 0x3a, 0x40);
    c.bubbleOtherText = QColor(0xe3, 0xe5, 0xe8);

    c.danger = QColor(0xf8, 0x71, 0x71);
    c.online = QColor(0x3b, 0xa5, 0x5d);
    c.offline = QColor(0x5c, 0x60, 0x67);
    c.avatarText = QColor(0xff, 0xff, 0xff);
    return c;
}

Theme &Theme::instance()
{
    static Theme t;
    return t;
}

Theme::Theme()
{
    rebuild();

    if (QGuiApplication::styleHints()) {
        QObject::connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this,
                         [this](Qt::ColorScheme) {
                             if (m_forced) return;
                             rebuild();
                             emit changed();
                         });
    }
}

void Theme::rebuild()
{
    if (m_forced) {
        m_colors = m_dark ? darkColors() : lightColors();
        return;
    }

    Qt::ColorScheme scheme = Qt::ColorScheme::Light;
    if (QGuiApplication::styleHints()) {
        scheme = QGuiApplication::styleHints()->colorScheme();
    }

    m_dark = (scheme == Qt::ColorScheme::Dark);
    m_colors = m_dark ? darkColors() : lightColors();
}

void Theme::setForcedDark(bool dark)
{
    m_forced = true;
    m_dark = dark;
    rebuild();
    emit changed();
}

void Theme::clearForced()
{
    m_forced = false;
    rebuild();
    emit changed();
}

QString Theme::styleSheet() const
{
    const ThemeColors &c = m_colors;

    return QStringLiteral(R"(
        QMainWindow, QDialog { background-color: %1; }
        QWidget { color: %2; }
        QLabel { color: %2; background: transparent; }

        /* 角色化标签：随主题自动换色 */
        QLabel[role="brand"] { font-size: 15px; font-weight: 600; padding-left: 6px; }
        QLabel[role="title"] { font-size: 16px; font-weight: 600; }
        QLabel[role="sub"]   { color: %5; font-size: 12px; }
        QLabel[role="dim"]   { color: %5; font-size: 11px; padding-left: 6px; }
        QLabel[role="hint"]  { color: %5; }
        QLabel[role="hint"][error="true"] { color: %13; }

        QListWidget {
            background: %3;
            border: none;
            outline: none;
        }
        QListWidget::item {
            padding: 8px 12px;
            border-radius: 6px;
            color: %2;
        }
        QListWidget::item:hover { background: %10; }
        QListWidget::item:selected { background: %8; color: %9; }

        QListView { background: %1; border: none; }

        QPlainTextEdit, QTextEdit, QLineEdit, QSpinBox {
            background: %4;
            border: 1px solid %6;
            border-radius: 8px;
            padding: 8px;
            color: %2;
            selection-background-color: %7;
            selection-color: %11;
        }

        QPushButton {
            padding: 6px 16px;
            border-radius: 6px;
            background: %10;
            border: 1px solid %6;
            color: %2;
        }
        QPushButton:hover { background: %12; }
        QPushButton:pressed { background: %8; }
        QPushButton:disabled { color: %5; }

        QSplitter::handle { background: %6; width: 1px; }

        QMenu {
            background: %3;
            border: 1px solid %6;
            color: %2;
        }
        QMenu::item { padding: 6px 20px; }
        QMenu::item:selected { background: %8; color: %9; }

        QScrollBar:vertical {
            background: transparent;
            width: 10px;
            margin: 0;
        }
        QScrollBar::handle:vertical {
            background: %6;
            border-radius: 5px;
            min-height: 24px;
        }
        QScrollBar::handle:vertical:hover { background: %5; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
        QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }

        QToolTip {
            background: %3;
            color: %2;
            border: 1px solid %6;
            padding: 4px;
        }
    )")
        .arg(c.windowBg.name(),      // 1
             c.text.name(),          // 2
             c.panelBg.name(),       // 3
             c.inputBg.name(),       // 4
             c.textDim.name(),       // 5
             c.border.name(),        // 6
             c.accent.name(),        // 7
             c.selectionBg.name(),   // 8
             c.selectionText.name(), // 9
             c.buttonBg.name(),      // 10
             c.bubbleMineText.name(),// 11
             c.buttonHover.name(),   // 12
             c.danger.name());       // 13
}

void Theme::applyTo(QWidget *window) const
{
    if (window) window->setStyleSheet(styleSheet());
}

} // namespace tychat
