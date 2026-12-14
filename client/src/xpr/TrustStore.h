#pragma once

#include <QHash>
#include <QString>

namespace xpr {

/**
 * 信任状态。
 *
 * 信任的对象是**清单内容**而不是插件名：记下用户确认时的清单哈希，
 * 之后只要 plugin.json 改了一个字节（升级、改权限、被篡改），
 * storedHash 与 currentHash 就对不上，需要重新确认。
 */
struct TrustInfo
{
    QString storedHash;  // 用户上次确认时的清单哈希；空 = 从未信任
    QString currentHash; // 当前磁盘上清单的哈希

    bool trusted() const { return !storedHash.isEmpty() && storedHash == currentHash; }

    /** 是否需要弹确认框 */
    bool needsConfirm() const { return !trusted(); }

    /** 之前信任过，但清单变了（升级或被改） */
    bool changed() const { return !storedHash.isEmpty() && storedHash != currentHash; }
};

/**
 * 信任记录的存储后端。
 *
 * 抽成接口是为了让内核的信任判断可以脱离 QSettings 单测，
 * 也方便将来换成签名验证（存的是签名而不是哈希）。
 */
class TrustStore
{
public:
    virtual ~TrustStore() = default;

    virtual QString storedHash(const QString &pluginId) const = 0;
    virtual void setHash(const QString &pluginId, const QString &hash) = 0;
    virtual void clear(const QString &pluginId) = 0;
};

/** 生产实现：QSettings（%APPDATA%/TYChat/TYChat.ini 的 plugins/trusted/<id>） */
class SettingsTrustStore : public TrustStore
{
public:
    /** @param settingsPath 为空时用 QSettings 默认位置；测试可传临时 .ini */
    explicit SettingsTrustStore(const QString &settingsPath = QString());

    QString storedHash(const QString &pluginId) const override;
    void setHash(const QString &pluginId, const QString &hash) override;
    void clear(const QString &pluginId) override;

private:
    QString m_path;
};

/** 测试实现：纯内存 */
class MemoryTrustStore : public TrustStore
{
public:
    QString storedHash(const QString &pluginId) const override { return m_hashes.value(pluginId); }
    void setHash(const QString &pluginId, const QString &hash) override { m_hashes.insert(pluginId, hash); }
    void clear(const QString &pluginId) override { m_hashes.remove(pluginId); }

private:
    QHash<QString, QString> m_hashes;
};

} // namespace xpr
