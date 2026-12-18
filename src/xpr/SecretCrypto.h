#pragma once

#include <QString>

namespace xpr {

/**
 * 插件配置里 secret 字段的静态保护（Windows DPAPI，当前用户作用域）。
 * 存储格式：字符串 "dpapi:" + base64(CryptProtectData 的输出)。
 * 非 Windows 平台退化为明文（仅开发用）。
 */
QString protectSecret(const QString &plain, QString *error = nullptr);
QString unprotectSecret(const QString &stored, QString *error = nullptr);
bool isProtectedSecret(const QString &stored);

} // namespace xpr
