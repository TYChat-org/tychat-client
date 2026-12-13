#include "core/Discovery.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAddressEntry>
#include <QNetworkInterface>

#include <algorithm>

namespace tychat {

namespace {

const QStringList &virtualPatterns()
{
    static const QStringList patterns = {
        QStringLiteral("vEthernet"),
        QStringLiteral("VMware"),
        QStringLiteral("VirtualBox"),
        QStringLiteral("Hyper-V"),
        QStringLiteral("WSL"),
        QStringLiteral("TAP-"),
        QStringLiteral("Tap-Windows"),
        QStringLiteral("Tailscale"),
        QStringLiteral("ZeroTier"),
        QStringLiteral("Steam"),
        QStringLiteral("Docker"),
        QStringLiteral("Npcap"),
        QStringLiteral("Radmin"),
        QStringLiteral("OpenVPN"),
        QStringLiteral("WireGuard"),
        QStringLiteral("Loopback"),
    };
    return patterns;
}

} // namespace

Discovery::Discovery(QObject *parent)
    : QObject(parent)
{
    m_socket = new QUdpSocket(this);
    m_timeout.setSingleShot(true);

    connect(m_socket, &QUdpSocket::readyRead, this, &Discovery::onReadyRead);
    connect(&m_timeout, &QTimer::timeout, this, &Discovery::onTimeout);
}

Discovery::~Discovery()
{
    stop();
}

bool Discovery::isVirtualInterface(const QString &name)
{
    for (const QString &p : virtualPatterns()) {
        if (name.contains(p, Qt::CaseInsensitive)) return true;
    }
    return false;
}

int Discovery::scoreAddress(const QHostAddress &addr)
{
    const quint32 ip = addr.toIPv4Address();
    const quint32 a = (ip >> 24) & 0xff;
    const quint32 b = (ip >> 16) & 0xff;

    // 169.254.0.0/16：DHCP 失败时的链路本地地址，最不可信
    if (a == 169 && b == 254) return 0;

    const bool isPrivate =
        (a == 10) ||
        (a == 192 && b == 168) ||
        (a == 172 && b >= 16 && b <= 31);

    return isPrivate ? 30 : 10;
}

void Discovery::start(quint16 discoveryPort, int timeoutMs, const QStringList &extraTargets)
{
    stop();

    m_results.clear();
    m_seen.clear();

    if (!m_socket->bind(QHostAddress::AnyIPv4, 0)) {
        emit finished({});
        return;
    }
    // 不需要显式设置 SO_BROADCAST：Qt 的 QNativeSocketEngine 在 writeDatagram
    // 检测到目标是广播地址时会自行处理（公开的 SocketOption 枚举里没有该选项）。

    // 目标集合：全局广播 + 回环 + 每个物理网卡的定向广播
    QSet<QString> targets;
    targets.insert(QStringLiteral("255.255.255.255"));
    for (const QString &t : extraTargets) targets.insert(t);

    for (const QNetworkInterface &iface : QNetworkInterface::allInterfaces()) {
        const auto flags = iface.flags();
        if (!(flags & QNetworkInterface::IsUp)) continue;
        if (!(flags & QNetworkInterface::IsRunning)) continue;
        if (flags & QNetworkInterface::IsLoopBack) continue;
        if (isVirtualInterface(iface.name()) || isVirtualInterface(iface.humanReadableName())) {
            continue;
        }

        for (const QNetworkAddressEntry &entry : iface.addressEntries()) {
            if (entry.ip().protocol() != QAbstractSocket::IPv4Protocol) continue;
            if (entry.ip().isLoopback()) continue;
            const QHostAddress bcast = entry.broadcast();
            if (!bcast.isNull()) targets.insert(bcast.toString());
        }
    }

    const QByteArray packet = QByteArray(proto::Discovery::kDiscover);
    for (const QString &target : targets) {
        m_socket->writeDatagram(packet, QHostAddress(target), discoveryPort);
    }

    m_timeout.start(timeoutMs);
}

void Discovery::stop()
{
    m_timeout.stop();
    if (m_socket && m_socket->state() != QAbstractSocket::UnconnectedState) {
        m_socket->close();
    }
}

bool Discovery::isRunning() const
{
    return m_timeout.isActive();
}

void Discovery::onReadyRead()
{
    while (m_socket && m_socket->hasPendingDatagrams()) {
        QByteArray datagram;
        datagram.resize(int(m_socket->pendingDatagramSize()));

        QHostAddress sender;
        quint16 senderPort = 0;
        if (m_socket->readDatagram(datagram.data(), datagram.size(), &sender, &senderPort) < 0) {
            continue;
        }

        const QString text = QString::fromUtf8(datagram).trimmed();
        if (!text.startsWith(QLatin1String(proto::Discovery::kPrefix) + QLatin1Char('|'))) continue;

        const QStringList parts = text.split(QLatin1Char('|'));
        if (parts.size() < 3) continue;
        if (parts.at(1) != QLatin1String(proto::Discovery::kAdvertiseTag)) continue;

        const QByteArray json = text.mid(text.indexOf(QLatin1Char('|'), text.indexOf(QLatin1Char('|')) + 1) + 1).toUtf8();
        const QJsonDocument doc = QJsonDocument::fromJson(json);
        if (!doc.isObject()) continue;

        const QJsonObject obj = doc.object();

        HubInfo info;
        info.id = obj.value(QStringLiteral("id")).toString();
        info.port = quint16(obj.value(QStringLiteral("port")).toInt(0));
        info.name = obj.value(QStringLiteral("name")).toString();
        info.users = obj.value(QStringLiteral("users")).toInt(0);
        info.version = obj.value(QStringLiteral("ver")).toString();
        info.proto = obj.value(QStringLiteral("proto")).toInt(0);
        info.address = sender.toString();

        if (info.port == 0) continue;

        const QString key = info.id.isEmpty()
                                ? QStringLiteral("%1:%2").arg(info.address).arg(info.port)
                                : info.id;
        if (m_seen.contains(key)) continue;
        m_seen.insert(key);

        m_results.append(info);
        emit found(info);
    }
}

void Discovery::onTimeout()
{
    stop();
    emit finished(m_results);
}

} // namespace tychat
