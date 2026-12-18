#include "xpr/SecretCrypto.h"

#include <QByteArray>

#ifdef Q_OS_WIN
#include <windows.h>
#include <wincrypt.h>
#endif

namespace xpr {

namespace {
const char kPrefix[] = "dpapi:";
} // namespace

bool isProtectedSecret(const QString &stored)
{
    return stored.startsWith(QLatin1String(kPrefix));
}

QString protectSecret(const QString &plain, QString *error)
{
#ifdef Q_OS_WIN
    const QByteArray bytes = plain.toUtf8();
    DATA_BLOB in;
    in.pbData = reinterpret_cast<BYTE *>(const_cast<char *>(bytes.constData()));
    in.cbData = static_cast<DWORD>(bytes.size());
    DATA_BLOB out{};
    if (!CryptProtectData(&in, L"TYChat plugin config", nullptr, nullptr, nullptr, 0, &out)) {
        if (error) *error = QStringLiteral("DPAPI 加密失败（GetLastError=%1）").arg(GetLastError());
        return QString();
    }
    const QByteArray b64 = QByteArray(reinterpret_cast<const char *>(out.pbData), int(out.cbData)).toBase64();
    LocalFree(out.pbData);
    return QString::fromLatin1(kPrefix) + QString::fromLatin1(b64);
#else
    Q_UNUSED(error);
    return plain;
#endif
}

QString unprotectSecret(const QString &stored, QString *error)
{
#ifdef Q_OS_WIN
    if (!isProtectedSecret(stored)) {
        if (error) *error = QStringLiteral("不是 DPAPI 加密值");
        return QString();
    }
    const QByteArray raw = QByteArray::fromBase64(stored.mid(int(QLatin1String(kPrefix).size())).toLatin1());
    if (raw.isEmpty()) {
        if (error) *error = QStringLiteral("DPAPI 密文为空");
        return QString();
    }
    DATA_BLOB in;
    in.pbData = reinterpret_cast<BYTE *>(const_cast<char *>(raw.constData()));
    in.cbData = static_cast<DWORD>(raw.size());
    DATA_BLOB out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, 0, &out)) {
        if (error) *error = QStringLiteral("DPAPI 解密失败（GetLastError=%1）").arg(GetLastError());
        return QString();
    }
    const QString plain = QString::fromUtf8(reinterpret_cast<const char *>(out.pbData), int(out.cbData));
    LocalFree(out.pbData);
    return plain;
#else
    Q_UNUSED(error);
    return stored;
#endif
}

} // namespace xpr
