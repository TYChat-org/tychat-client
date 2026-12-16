#include "ui/LoginDialog.h"

#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QVBoxLayout>

#include "core/Protocol.h"
#include "ui/Theme.h"

namespace tychat {

LoginDialog::LoginDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(QStringLiteral("连接到 TYChat"));
    setModal(true);
    Theme::instance().applyTo(this);
    connect(&Theme::instance(), &Theme::changed, this, [this] {
        Theme::instance().applyTo(this);
    });
    buildUi();
    loadSettings();
}

void LoginDialog::buildUi()
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(20, 18, 20, 16);
    root->setSpacing(12);

    auto *tip = new QLabel(QStringLiteral("填写内网服务器的地址，或点「自动发现」在同网段内查找。"), this);
    tip->setWordWrap(true);
    tip->setProperty("role", "hint");
    root->addWidget(tip);

    auto *form = new QFormLayout();
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form->setSpacing(10);

    m_hostEdit = new QLineEdit(this);
    m_hostEdit->setPlaceholderText(QStringLiteral("192.168.1.100"));
    form->addRow(QStringLiteral("服务器"), m_hostEdit);

    m_portSpin = new QSpinBox(this);
    m_portSpin->setRange(1, 65535);
    m_portSpin->setValue(proto::kDefaultPort);
    form->addRow(QStringLiteral("端口"), m_portSpin);

    m_inviteEdit = new QLineEdit(this);
    m_inviteEdit->setPlaceholderText(QStringLiteral("向管理员索取，例如 ABC123"));
    m_inviteEdit->setMaxLength(32);
    form->addRow(QStringLiteral("邀请码"), m_inviteEdit);

    m_nameEdit = new QLineEdit(this);
    m_nameEdit->setPlaceholderText(QStringLiteral("显示给同事看的名字"));
    m_nameEdit->setMaxLength(proto::kMaxNameLen);
    form->addRow(QStringLiteral("昵称"), m_nameEdit);

    root->addLayout(form);

    auto *discoverRow = new QHBoxLayout();
    m_discoverBtn = new QPushButton(QStringLiteral("自动发现"), this);
    m_status = new QLabel(this);
    m_status->setProperty("role", "hint");
    discoverRow->addWidget(m_discoverBtn);
    discoverRow->addWidget(m_status, 1);
    root->addLayout(discoverRow);

    m_hubList = new QListWidget(this);
    m_hubList->setMaximumHeight(96);
    m_hubList->setVisible(false);
    root->addWidget(m_hubList);

    auto *buttons = new QHBoxLayout();
    buttons->addStretch();
    auto *cancelBtn = new QPushButton(QStringLiteral("取消"), this);
    auto *okBtn = new QPushButton(QStringLiteral("连接"), this);
    okBtn->setDefault(true);
    buttons->addWidget(cancelBtn);
    buttons->addWidget(okBtn);
    root->addLayout(buttons);

    connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
    connect(okBtn, &QPushButton::clicked, this, &LoginDialog::onAcceptClicked);
    connect(m_discoverBtn, &QPushButton::clicked, this, &LoginDialog::onDiscoverClicked);
    connect(m_hubList, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        if (!item) return;
        const QString addr = item->data(Qt::UserRole).toString();
        const QStringList parts = addr.split(QLatin1Char(':'));
        if (parts.size() == 2) {
            m_hostEdit->setText(parts[0]);
            m_portSpin->setValue(parts[1].toUShort());
        }
    });

    resize(440, 320);
}

void LoginDialog::loadSettings()
{
    QSettings s;
    s.beginGroup(QStringLiteral("login"));
    m_hostEdit->setText(s.value(QStringLiteral("host")).toString());
    const int port = s.value(QStringLiteral("port"), int(proto::kDefaultPort)).toInt();
    m_portSpin->setValue(port > 0 ? port : int(proto::kDefaultPort));
    m_nameEdit->setText(s.value(QStringLiteral("name")).toString());
    s.endGroup();
}

void LoginDialog::saveSettings() const
{
    QSettings s;
    s.beginGroup(QStringLiteral("login"));
    s.setValue(QStringLiteral("host"), m_hostEdit->text().trimmed());
    s.setValue(QStringLiteral("port"), m_portSpin->value());
    s.setValue(QStringLiteral("name"), m_nameEdit->text().trimmed());
    s.endGroup();
}

QString LoginDialog::host() const
{
    return m_hostEdit->text().trimmed();
}

quint16 LoginDialog::port() const
{
    return quint16(m_portSpin->value());
}

QString LoginDialog::invite() const
{
    return m_inviteEdit->text().trimmed();
}

QString LoginDialog::nickname() const
{
    const QString n = m_nameEdit->text().trimmed();
    return n.isEmpty() ? QStringLiteral("匿名") : n.left(proto::kMaxNameLen);
}

void LoginDialog::setStatus(const QString &text, bool isError)
{
    m_status->setText(text);
    m_status->setProperty("error", isError);
    // 属性变化需要重新 polish 才会应用 QSS 选择器
    m_status->style()->unpolish(m_status);
    m_status->style()->polish(m_status);
}

void LoginDialog::startDiscovery()
{
    if (m_discovery) return;

    m_discovery = new Discovery(this);
    connect(m_discovery, &Discovery::found, this, &LoginDialog::onHubFound);
    connect(m_discovery, &Discovery::finished, this, &LoginDialog::onDiscoveryFinished);

    m_hubList->clear();
    m_hubList->setVisible(false);
    setStatus(QStringLiteral("正在搜索同网段的服务器…"));
    m_discoverBtn->setEnabled(false);

    m_discovery->start();
}

void LoginDialog::onDiscoverClicked()
{
    startDiscovery();
}

void LoginDialog::onHubFound(const Discovery::HubInfo &hub)
{
    auto *item = new QListWidgetItem(
        QStringLiteral("%1  —  %2:%3   在线 %4 人")
            .arg(hub.name.isEmpty() ? QStringLiteral("未命名服务器") : hub.name)
            .arg(hub.address)
            .arg(hub.port)
            .arg(hub.users),
        m_hubList);
    item->setData(Qt::UserRole, QStringLiteral("%1:%2").arg(hub.address).arg(hub.port));
    m_hubList->setVisible(true);

    // 自动填入第一个结果
    if (m_hubList->count() == 1) {
        m_hostEdit->setText(hub.address);
        m_portSpin->setValue(hub.port);
    }
}

void LoginDialog::onDiscoveryFinished()
{
    m_discoverBtn->setEnabled(true);

    const int n = m_hubList->count();
    if (n == 0) {
        setStatus(QStringLiteral("没有找到服务器，请手动填写地址"), true);
    } else {
        setStatus(QStringLiteral("找到 %1 台服务器").arg(n));
    }

    if (m_discovery) {
        m_discovery->deleteLater();
        m_discovery = nullptr;
    }
}

void LoginDialog::onAcceptClicked()
{
    if (host().isEmpty()) {
        setStatus(QStringLiteral("请填写服务器地址"), true);
        m_hostEdit->setFocus();
        return;
    }
    if (invite().isEmpty()) {
        setStatus(QStringLiteral("请填写邀请码"), true);
        m_inviteEdit->setFocus();
        return;
    }
    saveSettings();
    accept();
}

} // namespace tychat
