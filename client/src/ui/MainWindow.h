#pragma once

#include <QMainWindow>

class QLabel;

/**
 * TYChat 主窗口。
 *
 * M0 阶段仅作为构建脚手架的最小可运行窗口；M3 会替换为完整的三栏聊天布局。
 */
class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

private:
    void buildPlaceholderUi();

    QLabel *m_placeholder = nullptr;
};
