#pragma once

#include <QHostAddress>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QUdpSocket>

#include "core/Protocol.h"

namespace tychat {

/**
 * 客户端侧的 UDP 广播发现。
 *
 * 行为：
 *  1. 向 255.255.255.255、本机回环、每个物理网卡的定向广播地址各发一份 DISCOVER
 *  2. 收集 ADVERTISE 应答，按 id 去重（同一 Hub 会从多个网卡各回一份）
 *  3. 超时后 emit finished
 *
 * 虚拟网卡（VMware/Hyper-V/WSL/Steam 等）必须在发送前排除，否则只会打到宿主机自己。
 */
class Discovery : public QObject
{
    Q_OBJECT

public:
    struct HubInfo
    {
        QString id;
        QString address;
        quint16 port = 0;
        QString name;
        int users = 0;
        QString version;
        int proto = 0;
    };

    explicit Discovery(QObject *parent = nullptr);
    ~Discovery() override;

    /**
     * @param discoveryPort 发现端口，默认 47811
     * @param timeoutMs     等待窗口
     * @param extraTargets  额外单播目标（测试用 "127.0.0.1"）
     */
    void start(quint16 discoveryPort = proto::kDiscoveryPort,
               int timeoutMs = proto::kDiscoveryWaitMs,
               const QStringList &extraTargets = QStringList());

    void stop();
    bool isRunning() const;

    QList<HubInfo> results() const { return m_results; }

    /** 虚拟/隧道网卡判断 */
    static bool isVirtualInterface(const QString &name);

    /** 地址优先级：私有地址 > 公网/其它 > 链路本地 */
    static int scoreAddress(const QHostAddress &addr);

signals:
    void found(const tychat::Discovery::HubInfo &hub);
    void finished(const QList<tychat::Discovery::HubInfo> &hubs);

private:
    void onReadyRead();
    void onTimeout();

    QUdpSocket *m_socket = nullptr;
    QTimer m_timeout;
    QList<HubInfo> m_results;
    QSet<QString> m_seen;
};

} // namespace tychat
