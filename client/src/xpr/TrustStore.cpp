#include "xpr/TrustStore.h"

#include <QSettings>

namespace xpr {

namespace {
const QString kKeyPrefix = QStringLiteral("plugins/trusted/");
}

SettingsTrustStore::SettingsTrustStore(const QString &settingsPath)
    : m_path(settingsPath)
{
}

QString SettingsTrustStore::storedHash(const QString &pluginId) const
{
    if (pluginId.isEmpty()) return QString();

    if (m_path.isEmpty()) {
        QSettings settings;
        return settings.value(kKeyPrefix + pluginId).toString();
    }

    QSettings settings(m_path, QSettings::IniFormat);
    return settings.value(kKeyPrefix + pluginId).toString();
}

void SettingsTrustStore::setHash(const QString &pluginId, const QString &hash)
{
    if (pluginId.isEmpty()) return;

    if (m_path.isEmpty()) {
        QSettings settings;
        settings.setValue(kKeyPrefix + pluginId, hash);
        return;
    }

    QSettings settings(m_path, QSettings::IniFormat);
    settings.setValue(kKeyPrefix + pluginId, hash);
}

void SettingsTrustStore::clear(const QString &pluginId)
{
    if (pluginId.isEmpty()) return;

    if (m_path.isEmpty()) {
        QSettings settings;
        settings.remove(kKeyPrefix + pluginId);
        return;
    }

    QSettings settings(m_path, QSettings::IniFormat);
    settings.remove(kKeyPrefix + pluginId);
}

} // namespace xpr
