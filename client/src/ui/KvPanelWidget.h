#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QWidget>

class QTableWidget;
class QLabel;

namespace tychat {

class PluginManager;

/**
 * `kv` 渲染器：插件只交键值行，主程序渲染成表格。
 *
 * 这是「最安全」的面板形态——插件不提供 HTML，也不可能注入样式，
 * 适合状态 / 指标 / 日志摘要这类只读内容。
 *
 * 数据来源：`UiPanelUpdate`（内核存下，这里按 pluginId + panelId 取）。
 *
 * rows 结构（docs/plugin-api.md §6.2）：
 *   [{ "label": "监听端口", "value": "8418", "level": "info" }]
 *   level ∈ info / ok / warn / error
 */
class KvPanelWidget : public QWidget
{
    Q_OBJECT

public:
    KvPanelWidget(const QString &pluginId, const QString &panelId,
                  PluginManager *manager, QWidget *parent = nullptr);

    /** 直接设置行（测试与手动刷新用） */
    void setRows(const QJsonArray &rows);

    int rowCount() const;

private:
    void applyPayload(const QJsonObject &payload);

    QString m_pluginId;
    QString m_panelId;
    QTableWidget *m_table = nullptr;
    QLabel *m_hint = nullptr;
};

} // namespace tychat
