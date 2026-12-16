#pragma once

#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>

namespace xpr {

/**
 * 每个插件一份的环形日志缓冲。
 *
 * 只保留最近 maxLines 行（默认 2000），避免长跑插件把内存吃满；
 * stderr 与 stdout（非 rpc 模式）都会进这里，面板据此显示。
 */
class PluginLog : public QObject
{
    Q_OBJECT

public:
    explicit PluginLog(int maxLines = 2000, QObject *parent = nullptr);

    void append(const QString &pluginId, const QString &line, bool isError = false);

    QStringList lines(const QString &pluginId) const;
    void clear(const QString &pluginId);

    int maxLines() const { return m_maxLines; }

signals:
    void lineAppended(const QString &pluginId, const QString &line, bool isError);

private:
    int m_maxLines;
    QHash<QString, QStringList> m_lines;
};

} // namespace xpr
