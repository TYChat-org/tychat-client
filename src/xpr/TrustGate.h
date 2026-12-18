#pragma once

#include <QString>
#include <QStringList>

#include "xpr/Manifest.h"
#include "xpr/TrustStore.h"

namespace xpr {

/** 用户对某个插件的授权记录（见 TrustStore.h）。TrustGate 封装信任存储与判定。 */
class TrustGate
{
public:
    TrustGate();
    ~TrustGate();
    TrustGate(const TrustGate &) = delete;
    TrustGate &operator=(const TrustGate &) = delete;

    /** 注入外部信任存储（不接管所有权）；默认自带 SettingsTrustStore */
    void setStore(TrustStore *store);
    TrustStore *store() const { return m_store; }

    TrustInfo info(const QString &id, const Manifest &m) const;
    void trust(const QString &id, const Manifest &m);
    void trustWithGrants(const QString &id, const Manifest &m, const QStringList &grants);
    void revoke(const QString &id);
    bool isAuthorized(const QString &id, const Manifest &m, const QString &permission) const;

private:
    TrustStore *m_store = nullptr;
    TrustStore *m_owned = nullptr;
};

} // namespace xpr
