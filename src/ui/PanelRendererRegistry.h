#pragma once

#include <QHash>
#include <QString>
#include <QStringList>

#include <functional>

class QWidget;

namespace tychat {

struct PluginInfo;
struct PluginPanel;

/** 渲染器工厂：给定插件与面板声明，产出一个 QWidget */
using PanelFactory =
    std::function<QWidget *(const PluginInfo &plugin, const PluginPanel &panel, QWidget *parent)>;

/**
 * 面板渲染器注册表。
 *
 * M3 之前，主程序用 `if (panel.type == "plugin-manager")` 硬编码判断渲染方式，
 * 每加一种面板形态都要改内核代码并重新编译。现在改成查表：
 *   panel.type → 工厂函数 → QWidget
 *
 * 注册的渲染器（v1）：html / kv / builtin.manager。
 * 未注册的渲染器返回 nullptr，由调用方显示「未知渲染器」占位——这正是自举可验证的证据：
 * 把 builtin.manager 的注册注释掉，插件管理面板就会变成占位提示。
 */
class PanelRendererRegistry
{
public:
    void registerFactory(const QString &renderer, PanelFactory factory);

    bool has(const QString &renderer) const { return m_factories.contains(renderer); }
    QStringList renderers() const { return m_factories.keys(); }

    /**
     * 创建面板控件。
     * @returns nullptr 表示该渲染器未注册（调用方负责显示占位）
     */
    QWidget *create(const PluginInfo &plugin, const PluginPanel &panel, QWidget *parent) const;

private:
    QHash<QString, PanelFactory> m_factories;
};

} // namespace tychat
