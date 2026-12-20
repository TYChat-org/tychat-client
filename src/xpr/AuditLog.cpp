#include "xpr/AuditLog.h"

#include <QDateTime>
#include <QJsonObject>

namespace xpr {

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
