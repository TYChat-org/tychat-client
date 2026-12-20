#pragma once

#include <QList>
#include <QPair>
#include <QString>

namespace tychat {
namespace PublisherTrust {

/** 是否已信任该发布者（keyId = SHA-256(公钥) 前 16 位 hex）。 */
bool isTrusted(const QString &keyId);

/** 记住信任的发布者（keyId -> 公钥 hex），写入 QSettings（publisherTrust/<keyId>）。 */
bool trust(const QString &keyId, const QString &publicKeyHex);

void untrust(const QString &keyId);

/** 已信任发布者列表：<keyId, 公钥 hex>。 */
QList<QPair<QString, QString>> list();

/** 记录某个插件安装时来自哪个发布者（QSettings：pluginPublisher/<插件id> = keyId）。 */
void rememberPluginPublisher(const QString &pluginId, const QString &keyId);
QString installedPublisher(const QString &pluginId);

} // namespace PublisherTrust
} // namespace tychat
