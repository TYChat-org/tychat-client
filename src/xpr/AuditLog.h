#pragma once

#include <QJsonArray>
#include <QList>
#include <QString>

namespace xpr {

/**
 * 客户端权限调用审计（P2 §4.3）：记录成功与被拒的「受权限保护的」宿主调用。
 * 仅内存保留最近 kMaxEntries 条（诊断包导出时写入 audit.json）。
 */
class AuditLog
{
public:
    struct Entry
    {
        qint64 ts = 0;
        QString pluginId;
        QString method;
        QString permission;
        bool ok = false;
    };

    static constexpr int kMaxEntries = 500;

    void record(const QString &pluginId, const QString &method, const QString &permission, bool ok);
    QList<Entry> entries() const { return m_entries; }
    int count() const { return m_entries.size(); }
    void clear() { m_entries.clear(); }
    QJsonArray toJson() const;

private:
    QList<Entry> m_entries;
};

} // namespace xpr
