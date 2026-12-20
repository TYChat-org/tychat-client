#include "core/Diagnostics.h"

#include "core/PluginManager.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSysInfo>
#include <QStringList>

namespace tychat {
namespace Diagnostics {

namespace {

quint32 crc32(const QByteArray &d)
{
    static quint32 table[256];
    static bool ready = false;
    if (!ready) {
        for (quint32 i = 0; i < 256; ++i) {
            quint32 c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xedb88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        ready = true;
    }
    quint32 c = 0xffffffffu;
    for (char ch : d) c = table[(c ^ quint8(ch)) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}

void put16(QByteArray &o, quint16 v)
{
    o.append(char(v & 0xff));
    o.append(char((v >> 8) & 0xff));
}

void put32(QByteArray &o, quint32 v)
{
    for (int i = 0; i < 4; ++i) o.append(char((v >> (8 * i)) & 0xff));
}

} // namespace

QByteArray buildZip(const QList<QPair<QString, QByteArray>> &files)
{
    struct Cd { QByteArray name; quint32 crc; quint32 size; quint32 offset; };
    QByteArray out;
    QList<Cd> cds;

    for (const auto &f : files) {
        const QByteArray name = f.first.toUtf8();
        const QByteArray data = f.second;
        const quint32 off = quint32(out.size());
        const quint32 c = crc32(data);
        put32(out, 0x04034b50);      // local file header
        put16(out, 20);              // version needed
        put16(out, 0x0800);          // UTF-8 file names
        put16(out, 0);               // method: store
        put16(out, 0);               // time
        put16(out, 0);               // date
        put32(out, c);
        put32(out, quint32(data.size()));
        put32(out, quint32(data.size()));
        put16(out, quint16(name.size()));
        put16(out, 0);               // extra len
        out.append(name);
        out.append(data);
        cds.append({name, c, quint32(data.size()), off});
    }
    const quint32 cdStart = quint32(out.size());
    for (const Cd &cd : cds) {
        put32(out, 0x02014b50);      // central directory header
        put16(out, 20);              // version made by
        put16(out, 20);              // version needed
        put16(out, 0x0800);
        put16(out, 0);
        put16(out, 0);
        put16(out, 0);
        put32(out, cd.crc);
        put32(out, cd.size);
        put32(out, cd.size);
        put16(out, quint16(cd.name.size()));
        put16(out, 0);               // extra
        put16(out, 0);               // comment
        put16(out, 0);               // disk start
        put16(out, 0);               // internal attrs
        put32(out, 0);               // external attrs
        put32(out, cd.offset);
        out.append(cd.name);
    }
    const quint32 cdSize = quint32(out.size()) - cdStart;
    put32(out, 0x06054b50);          // end of central directory
    put16(out, 0);
    put16(out, 0);
    put16(out, quint16(cds.size()));
    put16(out, quint16(cds.size()));
    put32(out, cdSize);
    put32(out, cdStart);
    put16(out, 0);
    return out;
}

bool exportBundle(const QString &zipPath, PluginManager *mgr, QString *error)
{
    QJsonObject manifest;
    manifest.insert(QStringLiteral("schema"), QStringLiteral("tychat-diagnostics/1"));
    manifest.insert(QStringLiteral("generatedAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    manifest.insert(QStringLiteral("appVersion"), QCoreApplication::applicationVersion());
    manifest.insert(QStringLiteral("appDir"), QCoreApplication::applicationDirPath());
    manifest.insert(QStringLiteral("platform"), QSysInfo::prettyProductName());

    QJsonArray plugins;
    QJsonArray audit;
    QJsonObject resources;
    QStringList traceLines;
    QList<QPair<QString, QByteArray>> files;

    if (mgr) {
        const QList<PluginInfo> list = mgr->plugins();
        for (const PluginInfo &p : list) {
            QJsonObject po;
            po.insert(QStringLiteral("id"), p.id);
            po.insert(QStringLiteral("name"), p.name);
            po.insert(QStringLiteral("version"), p.version);
            po.insert(QStringLiteral("type"), p.type);
            po.insert(QStringLiteral("dir"), p.dir);
            po.insert(QStringLiteral("valid"), p.valid);
            po.insert(QStringLiteral("running"), mgr->isRunning(p.id));
            po.insert(QStringLiteral("state"), int(mgr->stateOf(p.id)));
            po.insert(QStringLiteral("pid"), double(mgr->pidOf(p.id)));
            const xpr::TrustInfo ti = mgr->trustInfo(p.id);
            po.insert(QStringLiteral("trusted"), ti.trusted());
            po.insert(QStringLiteral("trustChanged"), ti.changed());
            po.insert(QStringLiteral("storedHash"), ti.storedHash);
            po.insert(QStringLiteral("currentHash"), ti.currentHash);
            plugins.append(po);

            QByteArray logText;
            const QStringList lines = mgr->logOf(p.id);
            for (const QString &l : lines) {
                logText.append(l.toUtf8());
                logText.append('\n');
                if (l.contains(QStringLiteral("[trace]")))
                    traceLines.append(p.id + QStringLiteral(": ") + l);
            }
            files.append({QStringLiteral("logs/%1.txt").arg(p.id), logText});
        }
        audit = mgr->auditJson();
        resources = mgr->resourceReport();
    }
    manifest.insert(QStringLiteral("pluginCount"), plugins.size());
    manifest.insert(QStringLiteral("plugins"), plugins);
    files.append({QStringLiteral("manifest.json"), QJsonDocument(manifest).toJson(QJsonDocument::Indented)});
    files.append({QStringLiteral("audit.json"), QJsonDocument(audit).toJson(QJsonDocument::Indented)});
    files.append({QStringLiteral("resources.json"), QJsonDocument(resources).toJson(QJsonDocument::Indented)});
    files.append({QStringLiteral("trace.txt"), traceLines.join(QLatin1Char('\n')).toUtf8()});

    const QByteArray zip = buildZip(files);
    QSaveFile f(zipPath);
    if (!f.open(QIODevice::WriteOnly)) {
        if (error) *error = QStringLiteral("无法写入诊断包：%1（%2）").arg(zipPath, f.errorString());
        return false;
    }
    if (f.write(zip) != zip.size() || !f.commit()) {
        if (error) *error = QStringLiteral("写入诊断包失败：%1（%2）").arg(zipPath, f.errorString());
        return false;
    }
    return true;
}

} // namespace Diagnostics
} // namespace tychat
