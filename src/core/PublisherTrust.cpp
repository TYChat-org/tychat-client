#include "core/PublisherTrust.h"

#include <QSettings>
#include <QStringList>

namespace tychat {
namespace PublisherTrust {

namespace {
const char *kGroup = "publisherTrust";

QString keyPath(const QString &keyId)
{
    return QStringLiteral("publisherTrust/") + keyId;
}
} // namespace

bool isTrusted(const QString &keyId)
{
    if (keyId.isEmpty()) return false;
    QSettings s;
    return s.contains(keyPath(keyId));
}

bool trust(const QString &keyId, const QString &publicKeyHex)
{
    if (keyId.isEmpty()) return false;
    QSettings s;
    s.setValue(keyPath(keyId), publicKeyHex);
    s.sync();
    return s.status() == QSettings::NoError;
}

void untrust(const QString &keyId)
{
    if (keyId.isEmpty()) return;
    QSettings s;
    s.remove(keyPath(keyId));
    s.sync();
}

QList<QPair<QString, QString>> list()
{
    QList<QPair<QString, QString>> out;
    QSettings s;
    s.beginGroup(QString::fromLatin1(kGroup));
    const QStringList keys = s.childKeys();
    for (const QString &k : keys) {
        out.append(qMakePair(k, s.value(k).toString()));
    }
    s.endGroup();
    return out;
}

void rememberPluginPublisher(const QString &pluginId, const QString &keyId)
{
    if (pluginId.isEmpty()) return;
    QSettings s;
    s.setValue(QStringLiteral("pluginPublisher/") + pluginId, keyId);
    s.sync();
}

QString installedPublisher(const QString &pluginId)
{
    if (pluginId.isEmpty()) return QString();
    QSettings s;
    return s.value(QStringLiteral("pluginPublisher/") + pluginId).toString();
}

} // namespace PublisherTrust
} // namespace tychat
