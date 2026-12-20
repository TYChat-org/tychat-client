#include "xpr/AuditLog.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>

namespace xpr {

namespace {

QByteArray entryToLine(const AuditLog::Entry &e)
{
    QJsonObject o;
    o.insert(QStringLiteral("ts"), double(e.ts));
    o.insert(QStringLiteral("pluginId"), e.pluginId);
    o.insert(QStringLiteral("method"), e.method);
    o.insert(QStringLiteral("permission"), e.permission);
    o.insert(QStringLiteral("ok"), e.ok);
    return QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n';
}

bool parseLine(const QByteArray &line, AuditLog::Entry *e)
{
    const QJsonDocument d = QJsonDocument::fromJson(line);
    if (!d.isObject()) return false;
    const QJsonObject o = d.object();
    e->ts = qint64(o.value(QStringLiteral("ts")).toDouble());
    e->pluginId = o.value(QStringLiteral("pluginId")).toString();
    e->method = o.value(QStringLiteral("method")).toString();
    e->permission = o.value(QStringLiteral("permission")).toString();
    e->ok = o.value(QStringLiteral("ok")).toBool();
    return true;
}

void readLines(const QString &path, QList<AuditLog::Entry> *out)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return;
    while (!f.atEnd()) {
        const QByteArray line = f.readLine().trimmed();
        if (line.isEmpty()) continue;
        AuditLog::Entry e;
        if (parseLine(line, &e)) out->append(e);
    }
}

} // namespace

AuditLog::AuditLog(const QString &filePath, int maxBytes)
    : m_maxBytes(maxBytes > 0 ? maxBytes : kDefaultMaxBytes)
{
    if (!filePath.isEmpty()) setFilePath(filePath);
}

void AuditLog::setFilePath(const QString &filePath)
{
    m_filePath = filePath;
    m_entries.clear();
    if (!filePath.isEmpty()) loadHistory();
}

void AuditLog::loadHistory()
{
    QList<Entry> hist;
    for (int i = kMaxHistoryFiles; i >= 1; --i)
        readLines(QStringLiteral("%1.%2").arg(m_filePath).arg(i), &hist);
    readLines(m_filePath, &hist);
    if (hist.size() > kMaxEntries) hist = hist.mid(hist.size() - kMaxEntries);
    m_entries = hist;
}

void AuditLog::appendFile(const Entry &e)
{
    if (m_filePath.isEmpty()) return;
    const QString dir = QFileInfo(m_filePath).absolutePath();
    if (!QDir().mkpath(dir)) return;
    if (QFileInfo::exists(m_filePath) && QFileInfo(m_filePath).size() >= m_maxBytes) {
        QFile::remove(QStringLiteral("%1.%2").arg(m_filePath).arg(kMaxHistoryFiles));
        for (int i = kMaxHistoryFiles - 1; i >= 1; --i) {
            const QString from = QStringLiteral("%1.%2").arg(m_filePath).arg(i);
            if (QFileInfo::exists(from))
                QFile::rename(from, QStringLiteral("%1.%2").arg(m_filePath).arg(i + 1));
        }
        QFile::rename(m_filePath, QStringLiteral("%1.1").arg(m_filePath));
    }
    QFile f(m_filePath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Append)) return; // 落盘失败不阻塞（内存环仍工作）
    f.write(entryToLine(e));
}

void AuditLog::record(const QString &pluginId, const QString &method, const QString &permission, bool ok)
{
    Entry e;
    e.ts = QDateTime::currentMSecsSinceEpoch();
    e.pluginId = pluginId;
    e.method = method;
    e.permission = permission;
    e.ok = ok;
    m_entries.append(e);
    while (m_entries.size() > kMaxEntries) m_entries.removeFirst();
    appendFile(e);
}

QJsonArray AuditLog::toJson() const
{
    QJsonArray arr;
    for (const Entry &e : m_entries) {
        QJsonObject o;
        o.insert(QStringLiteral("ts"), double(e.ts));
        o.insert(QStringLiteral("pluginId"), e.pluginId);
        o.insert(QStringLiteral("method"), e.method);
        o.insert(QStringLiteral("permission"), e.permission);
        o.insert(QStringLiteral("ok"), e.ok);
        arr.append(o);
    }
    return arr;
}

} // namespace xpr
