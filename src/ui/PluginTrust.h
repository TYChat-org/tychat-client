#pragma once

#include <QString>
#include <QStringList>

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
 * 弹确认框（逐项勾选权限）；返回 true 表示用户同意信任并继续。
 *
 * @param selectedPermissions 非空时：返回用户勾选的权限列表（未勾选的不授予）
 * @param preselected         非空时：按这份列表预勾选（修改授权场景）；
 *                            为空则默认勾选除 ChatSendAsUser 外的全部权限
 * @param parent 可为空（测试/无界面场景）
 */
bool confirmPluginTrust(QWidget *parent, const PluginInfo &plugin, const QString &currentHash,
                        bool changed, QStringList *selectedPermissions,
                        const QStringList *preselected = nullptr);

/**
 * 兼容旧调用：不带勾选结果（默认权限选择，确认框仍会显示勾选列表）。
 */
bool confirmPluginTrust(QWidget *parent, const PluginInfo &plugin, const QString &currentHash,
                        bool changed);

} // namespace tychat
