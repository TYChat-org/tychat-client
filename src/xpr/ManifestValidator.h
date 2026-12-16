#pragma once

#include <QString>

#include "xpr/Manifest.h"

namespace xpr {

/** 插件 id 合法性：1..64 字符，只允许字母、数字、连字符、下划线（与 v1 规则一致）。 */
bool isValidPluginId(const QString &id);

/**
 * 校验已解析的清单，并完成 v1 → v2 的兼容映射。
 *
 * 通过时：设置 valid = true、state = Validated、派生 legacyType 与 capabilities、
 * 解析面板文件的绝对路径。
 * 失败时：设置 valid = false、state = Rejected、error 写入原因。
 *
 * @param m 从 JSON 解析出的原始清单
 * @returns 校验后的清单（原对象被就地修改并返回）
 */
Manifest validateManifest(Manifest m);

/**
 * 读取并校验一个插件目录。
 * @param pluginDir 插件目录绝对路径
 * @param error 可选输出：失败原因
 */
Manifest validatePluginDir(const QString &pluginDir, QString *error = nullptr);

} // namespace xpr
