#include "xpr/TrustGate.h"

namespace xpr {

TrustGate::TrustGate()
{
    m_owned = new SettingsTrustStore();
    m_store = m_owned;
}

TrustGate::~TrustGate()
{
    delete m_owned;
}

void TrustGate::setStore(TrustStore *store)
{
    if (!store) return;
    m_store = store;
}

TrustInfo TrustGate::info(const QString &id, const Manifest &m) const
{
    TrustInfo info;
    if (!m_store) return info;
    const TrustRecord rec = m_store->record(id);
    info.storedHash = rec.hash;
    info.grants = rec.grants;
    info.currentHash = m.manifestHash; // 目录内容指纹（含代码/脚本）
    return info;
}

void TrustGate::trust(const QString &id, const Manifest &m)
{
    trustWithGrants(id, m, m.permissions);
}

void TrustGate::trustWithGrants(const QString &id, const Manifest &m, const QStringList &grants)
{
    if (!m_store) return;

    TrustRecord rec;
    rec.hash = m.manifestHash;
    // 只记录清单里确实声明的权限（防止 UI/调用方塞入未申请的权限）
    for (const QString &g : grants) {
        if (m.permissions.contains(g) && !rec.grants.contains(g)) rec.grants.append(g);
    }
    m_store->save(id, rec);
}

void TrustGate::revoke(const QString &id)
{
    if (m_store) m_store->clear(id);
}

bool TrustGate::isAuthorized(const QString &id, const Manifest &m, const QString &permission) const
{
    if (!m_store) return false;
    return m_store->record(id).grantsPermission(m.manifestHash, permission);
}

} // namespace xpr
