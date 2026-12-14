#include "xpr/TrustStore.h"

#include <QSettings>

#include <memory>

namespace xpr {

namespace {

const QString kKeyPrefix = QStringLiteral("plugins/trusted/");
const QString kGrantPrefix = QStringLiteral("plugins/grants/");
const QChar kListSeparator = QLatin1Char('\n');

/** QSettings 不可拷贝，这里按需构造：空路径用默认位置，否则用指定 ini */
std::unique_ptr<QSettings> openSettings(const QString &path)
{
    if (path.isEmpty()) return std::make_unique<QSettings>();
    return std::make_unique<QSettings>(path, QSettings::IniFormat);
}

} // namespace

SettingsTrustStore::SettingsTrustStore(const QString &settingsPath)
    : m_path(settingsPath)
{
}

TrustRecord SettingsTrustStore::record(const QString &pluginId) const
{
    TrustRecord rec;
    if (pluginId.isEmpty()) return rec;

    const auto settings = openSettings(m_path);
    rec.hash = settings->value(kKeyPrefix + pluginId).toString();

    const QString grants = settings->value(kGrantPrefix + pluginId).toString();
    if (!grants.isEmpty()) {
        rec.grants = grants.split(kListSeparator, Qt::SkipEmptyParts);
    }
    return rec;
}

void SettingsTrustStore::save(const QString &pluginId, const TrustRecord &record)
{
    if (pluginId.isEmpty()) return;

    const auto settings = openSettings(m_path);
    settings->setValue(kKeyPrefix + pluginId, record.hash);
    settings->setValue(kGrantPrefix + pluginId, record.grants.join(kListSeparator));
}

void SettingsTrustStore::clear(const QString &pluginId)
{
    if (pluginId.isEmpty()) return;

    const auto settings = openSettings(m_path);
    settings->remove(kKeyPrefix + pluginId);
    settings->remove(kGrantPrefix + pluginId);
}

} // namespace xpr
