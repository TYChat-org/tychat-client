// P2 技术债：客户端管道超时计数/熔断（PipelineService）与 TYCHAT_XPR=0 禁用开关（PluginManager）。

#include <QCoreApplication>
#include <QDir>
#include <QJsonObject>
#include <QStringList>
#include <QThread>
#include <QtGlobal>
#include <cstdio>

#include "core/PluginManager.h"
#include "xpr/Pipeline.h"
#include "xpr/PipelineService.h"
#include "xpr/PluginLog.h"

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond)                                                                \
    do {                                                                           \
        if (cond) { ++g_pass; }                                                    \
        else {                                                                     \
            ++g_fail;                                                              \
            std::fprintf(stderr, "FAIL  circuit line %d : %s\n", __LINE__, #cond); \
        }                                                                          \
    } while (0)

int runCircuitTests()
{
    constexpr int kTimeout = -32001; // errors::kTimeout

    // ---- 管道超时计数/熔断 ----
    {
        xpr::Pipeline pipeline;
        xpr::PluginLog log;
        xpr::PipelineService svc(&pipeline, &log);
        svc.setTimeoutCircuit(3, 80);
        auto timeoutOnce = [&svc](const QString &pid, int cid) {
            svc.track(pid, cid, [](bool, const QJsonObject &) {}, true);
            svc.finishCall(pid, cid, QJsonValue(), kTimeout, QStringLiteral("timeout"));
        };

        timeoutOnce(QStringLiteral("p"), 1);
        timeoutOnce(QStringLiteral("p"), 2);
        CHECK(svc.timeoutCount(QStringLiteral("p")) == 2);
        CHECK(!svc.isCircuitOpen(QStringLiteral("p")));

        // 成功回包清零连续超时计数
        svc.track(QStringLiteral("q"), 1, [](bool, const QJsonObject &) {}, true);
        svc.finishCall(QStringLiteral("q"), 1, QJsonValue(), kTimeout, QStringLiteral("timeout"));
        svc.track(QStringLiteral("q"), 2, [](bool, const QJsonObject &) {}, true);
        svc.finishCall(QStringLiteral("q"), 2, QJsonValue(), kTimeout, QStringLiteral("timeout"));
        CHECK(svc.timeoutCount(QStringLiteral("q")) == 2);
        svc.track(QStringLiteral("q"), 3, [](bool, const QJsonObject &) {}, true);
        svc.finishCall(QStringLiteral("q"), 3, QJsonObject(), 0, QString());
        CHECK(svc.timeoutCount(QStringLiteral("q")) == 0);
        CHECK(!svc.isCircuitOpen(QStringLiteral("q")));

        // 第 3 次连续超时 → 熔断；日志有记录
        timeoutOnce(QStringLiteral("p"), 3);
        CHECK(svc.isCircuitOpen(QStringLiteral("p")));
        CHECK(!svc.isCircuitOpen(QStringLiteral("r")));
        CHECK(log.lines(QStringLiteral("p")).join(QLatin1Char(' ')).contains(QStringLiteral("熔断")));
        CHECK(svc.timeoutCount(QStringLiteral("p")) == 0);

        // 冷却到期后自动恢复
        QThread::msleep(120);
        CHECK(!svc.isCircuitOpen(QStringLiteral("p")));

        // 非超时错误不计；非管道调用（默认 false）不计
        svc.track(QStringLiteral("e"), 1, [](bool, const QJsonObject &) {}, true);
        svc.finishCall(QStringLiteral("e"), 1, QJsonValue(), -32601, QStringLiteral("method not found"));
        CHECK(svc.timeoutCount(QStringLiteral("e")) == 0);
        svc.track(QStringLiteral("n"), 1, [](bool, const QJsonObject &) {});
        svc.finishCall(QStringLiteral("n"), 1, QJsonValue(), kTimeout, QStringLiteral("timeout"));
        CHECK(svc.timeoutCount(QStringLiteral("n")) == 0);
    }

    // ---- TYCHAT_XPR=0：插件系统总开关 ----
    {
        qputenv("TYCHAT_XPR", "0");
        tychat::PluginManager mgr;
        CHECK(mgr.isDisabled());
        CHECK(mgr.scan(QCoreApplication::applicationDirPath()) == 0);
        CHECK(mgr.plugins().isEmpty());
        qunsetenv("TYCHAT_XPR");
        tychat::PluginManager mgr2;
        CHECK(!mgr2.isDisabled());
    }

    std::printf("[circuit] 通过 %d 项，失败 %d 项（管道超时熔断 / TYCHAT_XPR=0）\n", g_pass, g_fail);
    return g_fail;
}
