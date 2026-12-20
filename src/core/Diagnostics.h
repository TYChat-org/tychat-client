#pragma once

#include <QByteArray>
#include <QList>
#include <QPair>
#include <QString>

namespace tychat {

class PluginManager;

namespace Diagnostics {

/** 打一个不压缩（store）的 ZIP（UTF-8 文件名），用于诊断包。 */
QByteArray buildZip(const QList<QPair<QString, QByteArray>> &files);

/**
 * 一键导出诊断包（ZIP）：manifest.json（插件清单/指纹/信任状态）、audit.json（客户端权限调用审计）、
 * resources.json（进程资源峰值）、trace.txt（[trace] 行汇总）、logs/<插件id>.txt（各插件日志）。
 */
bool exportBundle(const QString &zipPath, PluginManager *mgr, QString *error);

} // namespace Diagnostics
} // namespace tychat
