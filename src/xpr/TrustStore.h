#pragma once

#include <QHash>
#include <QString>
#include <QStringList>

namespace xpr {

/**
 * 用户对某个插件的授权记录。
 *
 * 关键原则：**清单只负责声明，不负责授予。**
 * hash   = 用户确认时的插件内容指纹（清单 + 除隐藏文件与根 settings/ 外的全部文件，含代码/脚本）
 * grants = 用户确认时勾选（或全选）的权限
 *
 * 两者只要有一个对不上，插件就拿不到权限：
 *   - hash 为空          → 从未信任
 *   - hash 与当前不符    → 清单变了，需要重新确认
 *   - grants 不含该权限  → 该权限未被授予
 */
struct TrustRecord
{
    QString hash;
    QStringList grants;

    bool trustedFor(const QString &currentHash) const
    {
        return !hash.isEmpty() && hash == currentHash;
    }

    bool grantsPermission(const QString &currentHash, const QString &permission) const
    {
        return trustedFor(currentHash) && grants.contains(permission);
    }
};

/**
 * 信任状态（供 UI 与诊断使用）。
 *
 * 信任的对象是**插件目录内容**而不是插件名：记下用户确认时的内容指纹，
 * 之后只要清单或任一被指纹覆盖的文件（含代码/脚本）改了一个字节（升级、被篡改），
 * storedHash 与 currentHash 就对不上，需要重新确认。
 */
struct TrustInfo
{
    QString storedHash;  // 用户上次确认时的内容指纹；空 = 从未信任
    QString currentHash; // 当前磁盘上插件目录内容指纹
    QStringList grants;  // 已授予的权限

    bool trusted() const { return !storedHash.isEmpty() && storedHash == currentHash; }

    /** 是否需要弹确认框 */
    bool needsConfirm() const { return !trusted(); }

    /** 之前信任过，但插件内容变了（升级或被改） */
    bool changed() const { return !storedHash.isEmpty() && storedHash != currentHash; }
};

/**
 * 信任与授权记录的存储后端。
 *
 * 抽成接口是为了让内核的权限判定可以脱离 QSettings 单测，
 * 也方便将来换成签名验证（存的是签名而不是哈希）。
 */
class TrustStore
{
public:
    virtual ~TrustStore() = default;

    virtual TrustRecord record(const QString &pluginId) const = 0;
    virtual void save(const QString &pluginId, const TrustRecord &record) = 0;
    virtual void clear(const QString &pluginId) = 0;
};

/** 生产实现：QSettings（%APPDATA%/TYChat/TYChat.ini） */
class SettingsTrustStore : public TrustStore
{
public:
    /** @param settingsPath 为空时用 QSettings 默认位置；测试可传临时 .ini */
    explicit SettingsTrustStore(const QString &settingsPath = QString());

    TrustRecord record(const QString &pluginId) const override;
    void save(const QString &pluginId, const TrustRecord &record) override;
    void clear(const QString &pluginId) override;

private:
    QString m_path;
};

/** 测试实现：纯内存 */
class MemoryTrustStore : public TrustStore
{
public:
    TrustRecord record(const QString &pluginId) const override { return m_records.value(pluginId); }
    void save(const QString &pluginId, const TrustRecord &record) override
    {
        m_records.insert(pluginId, record);
    }
    void clear(const QString &pluginId) override { m_records.remove(pluginId); }

private:
    QHash<QString, TrustRecord> m_records;
};

} // namespace xpr
