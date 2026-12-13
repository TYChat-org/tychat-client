#pragma once

#include <QDialog>
#include <QList>

#include "core/Discovery.h"

class QLineEdit;
class QSpinBox;
class QLabel;
class QPushButton;
class QListWidget;

namespace tychat {

/**
 * 登录面板：填写服务器地址与邀请码，或一键自动发现。
 *
 * 记住上次填写的服务器、端口、昵称（QSettings），不保存邀请码。
 */
class LoginDialog : public QDialog
{
    Q_OBJECT

public:
    explicit LoginDialog(QWidget *parent = nullptr);

    QString host() const;
    quint16 port() const;
    QString invite() const;
    QString nickname() const;

    /** 启动一次 UDP 发现 */
    void startDiscovery();

private slots:
    void onDiscoverClicked();
    void onHubFound(const tychat::Discovery::HubInfo &hub);
    void onDiscoveryFinished();
    void onAcceptClicked();

private:
    void buildUi();
    void loadSettings();
    void saveSettings() const;
    void setStatus(const QString &text, bool isError = false);

    QLineEdit *m_hostEdit = nullptr;
    QSpinBox *m_portSpin = nullptr;
    QLineEdit *m_inviteEdit = nullptr;
    QLineEdit *m_nameEdit = nullptr;
    QLabel *m_status = nullptr;
    QPushButton *m_discoverBtn = nullptr;
    QListWidget *m_hubList = nullptr;

    Discovery *m_discovery = nullptr;
};

} // namespace tychat
