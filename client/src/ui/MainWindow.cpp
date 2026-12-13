#include "ui/MainWindow.h"

#include <QFont>
#include <QLabel>
#include <QScreen>
#include <QStatusBar>
#include <QVBoxLayout>
#include <QWidget>

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    setWindowTitle(QStringLiteral("TYChat"));
    setMinimumSize(720, 480);
    resize(960, 640);

    buildPlaceholderUi();

    // 居中到主屏
    if (QScreen *screen = QGuiApplication::primaryScreen()) {
        const QRect avail = screen->availableGeometry();
        move(avail.center() - rect().center());
    }

    statusBar()->showMessage(QStringLiteral("骨架就绪 · 等待接入网络层"));
}

MainWindow::~MainWindow() = default;

void MainWindow::buildPlaceholderUi()
{
    auto *central = new QWidget(this);
    auto *layout = new QVBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);

    m_placeholder = new QLabel(central);
    m_placeholder->setAlignment(Qt::AlignCenter);
    m_placeholder->setTextFormat(Qt::RichText);
    m_placeholder->setText(
        QStringLiteral(
            "<div style='color:#8a8f98; font-size:13px;'>构建脚手架验证页</div>"
            "<div style='color:#dcdfe4; font-size:28px; font-weight:600; margin-top:8px;'>"
            "TYChat %1</div>"
            "<div style='color:#5c6370; font-size:12px; margin-top:10px;'>"
            "Qt %2 · %3</div>")
            .arg(QCoreApplication::applicationVersion(),
                 QString::fromLatin1(qVersion()),
                 QStringLiteral("M0 阶段")));

    QFont f = m_placeholder->font();
    f.setFamily(QStringLiteral("Microsoft YaHei UI"));
    m_placeholder->setFont(f);

    layout->addWidget(m_placeholder);
    setCentralWidget(central);
}
