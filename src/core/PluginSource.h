#pragma once

#include <QList>
#include <QString>

#include <functional>

namespace tychat {
namespace PluginSource {

/** 当前客户端的插件根目录（<appDir>/ExPlugin）。 */
QString baseDir();

/** 已保存的插件源（QSettings：pluginSource/url）：本地目录、index.json 路径，或 http(s) 基地址。 */
QString sourceUrl();
void setSourceUrl(const QString &source);

struct IndexEntry
{
    QString id;
    QString version;
    QString file;
};

struct UpdateInfo
{
    QString id;
    QString localVersion;   // 空 = 未安装
    QString remoteVersion;
    QString file;
    bool hasUpdate = false;
};

/** 读取源的 index.json：{"plugins":[{"id","version","file"}]}。 */
bool fetchIndex(const QString &source, QList<IndexEntry> *out, QString *error);

/** 对比源与本地已安装插件，给出可更新/已是最新列表。 */
bool checkUpdates(const QString &source, QList<UpdateInfo> *out, QString *error);

/**
 * 从源更新插件：必须带有效签名、发布者已受信任（PublisherTrust），且与本地已装插件的发布者一致。
 * 先下载/读取到临时文件，验证通过后 PluginPackage::install（覆盖前自动备份到 .backups）。
 * installedVersion 成功时写入新版本；stopRunning 同 PluginPackage::install。
 */
bool updateFromSource(const QString &id, const QString &source, QString *installedVersion, QString *error,
                      const std::function<bool(const QString &id, QString *error)> &stopRunning = {});

/**
 * 回滚到 .backups 中该插件最新的备份目录（<id>-<时间戳>）。
 * 回滚前会把当前版本也备份一份，因此重复「回滚」会在两个版本间切换。
 */
bool rollbackPlugin(const QString &id, QString *restoredVersion, QString *error,
                    const std::function<bool(const QString &id, QString *error)> &stopRunning = {});

/** 读取本地已装插件版本（不存在返回空）。 */
QString installedVersion(const QString &id);

} // namespace PluginSource
} // namespace tychat
