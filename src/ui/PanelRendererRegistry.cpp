#include "ui/PanelRendererRegistry.h"

#include "core/PluginManager.h"

namespace tychat {

void PanelRendererRegistry::registerFactory(const QString &renderer, PanelFactory factory)
{
    if (renderer.isEmpty() || !factory) return;
    m_factories.insert(renderer, std::move(factory));
}

QWidget *PanelRendererRegistry::create(const PluginInfo &plugin, const PluginPanel &panel,
                                       QWidget *parent) const
{
    const auto it = m_factories.constFind(panel.type);
    if (it == m_factories.constEnd()) return nullptr;

    // 工厂返回空也算未渲染，调用方统一按「未知渲染器」处理
    return it.value()(plugin, panel, parent);
}

} // namespace tychat
