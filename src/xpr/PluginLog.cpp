#include "xpr/PluginLog.h"

namespace xpr {

PluginLog::PluginLog(int maxLines, QObject *parent)
    : QObject(parent)
    , m_maxLines(maxLines > 0 ? maxLines : 1)
{
}

void PluginLog::append(const QString &pluginId, const QString &line, bool isError)
{
    if (pluginId.isEmpty()) return;

    QStringList &buf = m_lines[pluginId];
    buf.append(line);
    while (buf.size() > m_maxLines) buf.removeFirst();

    emit lineAppended(pluginId, line, isError);
}

QStringList PluginLog::lines(const QString &pluginId) const
{
    return m_lines.value(pluginId);
}

void PluginLog::clear(const QString &pluginId)
{
    m_lines.remove(pluginId);
}

} // namespace xpr
