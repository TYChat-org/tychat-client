#pragma once

#include <QString>

class QWidget;

namespace tychat {

struct PluginInfo;

/** 权限名 → 人话（未知权限原样返回，不做猜测） */
QString permissionLabel(const QString &permission);

/**
 * 生成信任确认框的富文本内容。
 *
 * @param currentHash 当前清单哈希
 * @param changed     true 表示「上次确认过，但清单变了」
 */
QString formatTrustPrompt(const PluginInfo &plugin, const QString &currentHash, bool changed);

/**
 * 弹确认框；返回 true 表示用户同意信任并继续。
 *
 * @param parent 可为空（测试/无界面场景）
 */
bool confirmPluginTrust(QWidget *parent, const PluginInfo &plugin, const QString &currentHash,
                        bool changed);

} // namespace tychat
