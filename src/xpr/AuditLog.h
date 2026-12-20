#pragma once

#include <QJsonArray>
#include <QList>
#include <QString>

namespace xpr {

/**
 * 客户端权限调用审计（P2 §4.3）：记录成功与被拒的「受权限保护的」宿主调用。
 * 内存保留最近 kMaxEntries 条；可选落盘（setFilePath；默认不落盘）成 JSONL：
 * 文件超过 maxBytes 时轮转（audit.jsonl → .1 → .2），启动时读回历史（含轮转文件）。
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
    static constexpr int kMaxHistoryFiles = 2;
    static constexpr int kDefaultMaxBytes = 1024 * 1024;

    explicit AuditLog(const QString &filePath = QString(), int maxBytes = kDefaultMaxBytes);

    /** 设置落盘文件并加载历史（存在时）；空字符串 = 不落盘 */
    void setFilePath(const QString &filePath);
    QString filePath() const { return m_filePath; }

    void record(const QString &pluginId, const QString &method, const QString &permission, bool ok);
    QList<Entry> entries() const { return m_entries; }
    int count() const { return m_entries.size(); }
    /** 只清内存（不动落盘文件） */
    void clear() { m_entries.clear(); }
    QJsonArray toJson() const;

private:
    void loadHistory();
    void appendFile(const Entry &e);

    QList<Entry> m_entries;
    QString m_filePath;
    int m_maxBytes = kDefaultMaxBytes;
};

} // namespace xpr
