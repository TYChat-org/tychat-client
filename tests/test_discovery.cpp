// Discovery 测试：网卡筛选、地址打分、UDP 端到端。

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QThread>
#include <QUdpSocket>

#include <cstdio>
#include <functional>

#include "core/Discovery.h"
#include "core/Protocol.h"

using namespace tychat;

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (cond) {                                                            \
            ++g_pass;                                                          \
        } else {                                                               \
            ++g_fail;                                                          \
            std::fprintf(stderr, "FAIL  line %d : %s\n", __LINE__, #cond);     \
        }                                                                      \
    } while (0)

#define CHECK_EQ(actual, expected)                                             \
    do {                                                                       \
        const auto a_ = (actual);                                              \
        const auto e_ = (expected);                                            \
        if (a_ == e_) {                                                        \
            ++g_pass;                                                          \
        } else {                                                               \
            ++g_fail;                                                          \
            std::fprintf(stderr, "FAIL  line %d : %s != %s\n", __LINE__, #actual, #expected); \
        }                                                                      \
    } while (0)

static bool waitUntil(const std::function<bool()> &pred, int ms = 4000)
{
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        if (pred()) return true;
        QThread::msleep(5);
    }
    return pred();
}

// ---------------------------------------------------------------------------
// 假应答器
// ---------------------------------------------------------------------------
class FakeResponder
{
public:
    bool start()
    {
        if (!m_sock.bind(QHostAddress::AnyIPv4, 0)) return false;

        QObject::connect(&m_sock, &QUdpSocket::readyRead, &m_sock, [this] {
            while (m_sock.hasPendingDatagrams()) {
                QByteArray datagram;
                datagram.resize(int(m_sock.pendingDatagramSize()));

                QHostAddress sender;
                quint16 senderPort = 0;
                if (m_sock.readDatagram(datagram.data(), datagram.size(), &sender, &senderPort) < 0) {
                    continue;
                }
                if (!datagram.startsWith(QByteArray(proto::Discovery::kDiscover))) continue;

                const QByteArray resp =
                    "TYCHAT1|ADVERTISE|"
                    "{\"id\":\"srv_fake01\",\"port\":18418,\"name\":\"假中心\","
                    "\"users\":2,\"ver\":\"0.1.0\",\"proto\":1}";
                m_sock.writeDatagram(resp, sender, senderPort);
                ++answers;
            }
        });
        return true;
    }

    quint16 port() const { return m_sock.localPort(); }
    void stop() { m_sock.close(); }

    int answers = 0;

private:
    QUdpSocket m_sock;
};

// ---------------------------------------------------------------------------
// 静态判断
// ---------------------------------------------------------------------------

static void testVirtualInterfaceDetection()
{
    CHECK(Discovery::isVirtualInterface(QStringLiteral("vEthernet (WSL (Hyper-V firewall))")));
    CHECK(Discovery::isVirtualInterface(QStringLiteral("VMware Network Adapter VMnet8")));
    CHECK(Discovery::isVirtualInterface(QStringLiteral("VirtualBox Host-Only Network")));
    CHECK(Discovery::isVirtualInterface(QStringLiteral("Tailscale")));
    CHECK(Discovery::isVirtualInterface(QStringLiteral("SteamNet")));

    CHECK(!Discovery::isVirtualInterface(QStringLiteral("WLAN")));
    CHECK(!Discovery::isVirtualInterface(QStringLiteral("以太网")));
    CHECK(!Discovery::isVirtualInterface(QStringLiteral("Ethernet 2")));
}

static void testAddressScoring()
{
    CHECK_EQ(Discovery::scoreAddress(QHostAddress(QStringLiteral("192.168.1.37"))), 30);
    CHECK_EQ(Discovery::scoreAddress(QHostAddress(QStringLiteral("10.0.0.5"))), 30);
    CHECK_EQ(Discovery::scoreAddress(QHostAddress(QStringLiteral("172.16.0.1"))), 30);
    CHECK_EQ(Discovery::scoreAddress(QHostAddress(QStringLiteral("172.31.255.254"))), 30);
    CHECK_EQ(Discovery::scoreAddress(QHostAddress(QStringLiteral("169.254.10.20"))), 0);
    CHECK_EQ(Discovery::scoreAddress(QHostAddress(QStringLiteral("8.8.8.8"))), 10);

    CHECK(Discovery::scoreAddress(QHostAddress(QStringLiteral("192.168.1.1"))) >
          Discovery::scoreAddress(QHostAddress(QStringLiteral("169.254.1.1"))));
}

// ---------------------------------------------------------------------------
// 端到端
// ---------------------------------------------------------------------------

static void testFindsHub()
{
    FakeResponder responder;
    CHECK(responder.start());

    Discovery disc;
    bool finished = false;
    QList<Discovery::HubInfo> viaFinished;
    QObject::connect(&disc, &Discovery::finished,
                     [&](const QList<Discovery::HubInfo> &hubs) {
                         finished = true;
                         viaFinished = hubs;
                     });

    disc.start(responder.port(), 700, {QStringLiteral("127.0.0.1")});

    CHECK(waitUntil([&] { return finished; }, 4000));
    CHECK_EQ(disc.results().size(), 1);
    CHECK_EQ(viaFinished.size(), 1);

    if (!disc.results().isEmpty()) {
        const Discovery::HubInfo &h = disc.results().first();
        CHECK_EQ(h.id, QStringLiteral("srv_fake01"));
        CHECK_EQ(h.port, quint16(18418));
        CHECK_EQ(h.name, QStringLiteral("假中心"));
        CHECK_EQ(h.users, 2);
        CHECK_EQ(h.proto, 1);
        CHECK(!h.address.isEmpty());
    }

    CHECK(responder.answers >= 1);
    responder.stop();
}

static void testNoResponder()
{
    Discovery disc;
    bool finished = false;
    QObject::connect(&disc, &Discovery::finished, [&](const QList<Discovery::HubInfo> &) {
        finished = true;
    });

    disc.start(47966, 400); // 该端口无人监听

    CHECK(waitUntil([&] { return finished; }, 3000));
    CHECK_EQ(disc.results().size(), 0);
}

int runDiscoveryTests()
{
    testVirtualInterfaceDetection();
    testAddressScoring();
    testFindsHub();
    testNoResponder();

    std::printf("[discovery] 通过 %d 项，失败 %d 项\n", g_pass, g_fail);
    return g_fail;
}
