// 客户端诊断：权限审计（AuditLog）、诊断包 ZIP（store）与 exportBundle。

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <cstdio>

#include "core/Diagnostics.h"
#include "core/PluginManager.h"
#include "xpr/AuditLog.h"

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond)                                                             \
    do {                                                                        \
        if (cond) { ++g_pass; }                                                 \
        else {                                                                  \
            ++g_fail;                                                           \
            std::fprintf(stderr, "FAIL  diag line %d : %s\n", __LINE__, #cond); \
        }                                                                       \
    } while (0)

int runDiagnosticsTests()
{
    // ---- AuditLog：最近 500 条、JSON 字段 ----
    {
        xpr::AuditLog log;
        log.record(QStringLiteral("p1"), QStringLiteral("HostNotify"), QStringLiteral("Notify"), true);
        log.record(QStringLiteral("p1"), QStringLiteral("ChatSendAsUser"), QStringLiteral("ChatSendAsUser"), false);
        log.record(QStringLiteral("p2"), QStringLiteral("HostConfigSet"), QStringLiteral("ConfigWrite"), true);
        CHECK(log.count() == 3);
        const QJsonArray arr = log.toJson();
        CHECK(arr.size() == 3);
        const QJsonObject o0 = arr.at(0).toObject();
        CHECK(o0.value(QStringLiteral("pluginId")).toString() == QStringLiteral("p1"));
        CHECK(o0.value(QStringLiteral("method")).toString() == QStringLiteral("HostNotify"));
        CHECK(o0.value(QStringLiteral("permission")).toString() == QStringLiteral("Notify"));
        CHECK(o0.value(QStringLiteral("ok")).toBool() == true);
        CHECK(o0.value(QStringLiteral("ts")).toDouble() > 0);
        CHECK(arr.at(1).toObject().value(QStringLiteral("ok")).toBool() == false);
        CHECK(arr.at(2).toObject().value(QStringLiteral("pluginId")).toString() == QStringLiteral("p2"));
        for (int i = 0; i < 600; ++i)
            log.record(QStringLiteral("cap"), QStringLiteral("HostCapabilityCall"), QStringLiteral("CapabilityCall"), true);
        CHECK(log.count() == xpr::AuditLog::kMaxEntries); // 500
        const QJsonArray arr2 = log.toJson();
        CHECK(arr2.size() == 500);
        CHECK(arr2.at(0).toObject().value(QStringLiteral("pluginId")).toString() == QStringLiteral("cap"));
    }

    // ---- buildZip：本地头/EOCD/文件名 ----
    {
        QList<QPair<QString, QByteArray>> files;
        files.append({QStringLiteral("a.txt"), QByteArray("hello")});
        files.append({QStringLiteral("sub/b.json"), QByteArray("{\"k\":1}")});
        const QByteArray zip = tychat::Diagnostics::buildZip(files);
        CHECK(zip.startsWith(QByteArray("PK\x03\x04", 4)));
        CHECK(zip.contains("a.txt"));
        CHECK(zip.contains("sub/b.json"));
        CHECK(zip.contains("hello"));
        CHECK(zip.size() > 22);
        const quint8 *tail = reinterpret_cast<const quint8 *>(zip.constData()) + zip.size() - 22;
        const quint32 eocd = quint32(tail[0]) | (quint32(tail[1]) << 8) | (quint32(tail[2]) << 16) | (quint32(tail[3]) << 24);
        CHECK(eocd == 0x06054b50u);
        const quint16 entries = quint16(tail[10]) | (quint16(tail[11]) << 8);
        CHECK(entries == 2);
    }

    // ---- AuditLog 落盘/历史加载/轮转 ----
    {
        const QString dir = QDir(QCoreApplication::applicationDirPath())
                                .absoluteFilePath(QStringLiteral("../../tmp/pkg-test/diag-test"));
        QDir(dir).removeRecursively();
        CHECK(QDir().mkpath(dir));
        const QString path = dir + QStringLiteral("/audit.jsonl");
        {
            xpr::AuditLog log(path, 300);
            log.record(QStringLiteral("p1"), QStringLiteral("HostNotify"), QStringLiteral("Notify"), true);
            log.record(QStringLiteral("p2"), QStringLiteral("ChatSendAsUser"), QStringLiteral("ChatSendAsUser"), false);
            log.record(QStringLiteral("p3"), QStringLiteral("HostConfigSet"), QStringLiteral("ConfigWrite"), true);
            CHECK(log.count() == 3);
            CHECK(QFileInfo::exists(path));
            xpr::AuditLog reloaded(path);
            CHECK(reloaded.count() == 3);
            CHECK(reloaded.toJson().at(2).toObject().value(QStringLiteral("pluginId")).toString() == QStringLiteral("p3"));
        }
        {
            xpr::AuditLog log(path, 200);
            for (int i = 0; i < 10; ++i)
                log.record(QStringLiteral("cap%1").arg(i), QStringLiteral("HostCapabilityCall"),
                           QStringLiteral("CapabilityCall"), true);
        }
        CHECK(QFileInfo::exists(path + QStringLiteral(".1")));
        xpr::AuditLog merged(path);
        CHECK(merged.count() >= 3);
        CHECK(merged.count() <= xpr::AuditLog::kMaxEntries);
        const QJsonArray a2 = merged.toJson();
        CHECK(a2.last().toObject().value(QStringLiteral("pluginId")).toString().startsWith(QStringLiteral("cap")));
    }

    // ---- exportBundle：空插件管理器也能导出结构完整的诊断包 ----
    {
        const QString dir = QDir(QCoreApplication::applicationDirPath())
                                .absoluteFilePath(QStringLiteral("../../tmp/pkg-test/diag-test"));
        QDir(dir).removeRecursively();
        CHECK(QDir().mkpath(dir));
        const QString zipPath = dir + QStringLiteral("/diag.zip");
        tychat::PluginManager mgr;
        QString err;
        CHECK(tychat::Diagnostics::exportBundle(zipPath, &mgr, &err));
        CHECK(QFileInfo::exists(zipPath));
        CHECK(QFileInfo(zipPath).size() > 100);
        QFile f(zipPath);
        CHECK(f.open(QIODevice::ReadOnly));
        const QByteArray bytes = f.readAll();
        CHECK(bytes.contains("manifest.json"));
        CHECK(bytes.contains("audit.json"));
        CHECK(bytes.contains("resources.json"));
        CHECK(bytes.contains("trace.txt"));
    }

    std::printf("[diag] 通过 %d 项，失败 %d 项（权限审计/诊断包 ZIP）\n", g_pass, g_fail);
    return g_fail;
}
