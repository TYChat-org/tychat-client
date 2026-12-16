#include "ui/KvPanelWidget.h"

#include <QColor>
#include <QHeaderView>
#include <QLabel>
#include <QTableWidget>
#include <QVBoxLayout>

#include "core/PluginManager.h"

namespace tychat {

namespace {

QColor levelColor(const QString &level)
{
    if (level == QLatin1String("ok")) return QColor(0x27, 0xae, 0x60);
    if (level == QLatin1String("warn")) return QColor(0xd3, 0x8e, 0x00);
    if (level == QLatin1String("error")) return QColor(0xc0, 0x39, 0x2b);
    return QColor(0x33, 0x33, 0x33);
}

} // namespace

KvPanelWidget::KvPanelWidget(const QString &pluginId, const QString &panelId,
                             PluginManager *manager, QWidget *parent)
    : QWidget(parent)
    , m_pluginId(pluginId)
    , m_panelId(panelId)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(6);

    m_table = new QTableWidget(this);
    m_table->setColumnCount(2);
    m_table->setHorizontalHeaderLabels({QStringLiteral("项目"), QStringLiteral("值")});
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_table->verticalHeader()->setVisible(false);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionMode(QAbstractItemView::NoSelection);
    m_table->setAlternatingRowColors(true);
    layout->addWidget(m_table, 1);

    m_hint = new QLabel(QStringLiteral("等待插件推送数据…"), this);
    m_hint->setProperty("role", "dim");
    m_hint->setWordWrap(true);
    layout->addWidget(m_hint);

    if (manager) {
        connect(manager, &PluginManager::pluginPanelUpdated, this,
                [this](const QString &pluginId, const QJsonObject &payload) {
                    if (pluginId != m_pluginId) return;
                    applyPayload(payload);
                });

        // 面板可能在数据到达之后才被打开
        const QJsonObject initial = manager->panelData(m_pluginId, m_panelId);
        if (!initial.isEmpty()) applyPayload(initial);
    }
}

void KvPanelWidget::setRows(const QJsonArray &rows)
{
    m_table->setRowCount(int(rows.size()));

    for (int i = 0; i < rows.size(); ++i) {
        const QJsonObject row = rows.at(i).toObject();
        const QString label = row.value(QStringLiteral("label")).toString();
        const QString value = row.value(QStringLiteral("value")).toString();
        const QString level = row.value(QStringLiteral("level")).toString();

        auto *labelItem = new QTableWidgetItem(label);
        auto *valueItem = new QTableWidgetItem(value);
        valueItem->setForeground(levelColor(level));

        m_table->setItem(i, 0, labelItem);
        m_table->setItem(i, 1, valueItem);
    }

    m_hint->setText(rows.isEmpty() ? QStringLiteral("插件暂无数据")
                                   : QStringLiteral("共 %1 项").arg(rows.size()));
}

int KvPanelWidget::rowCount() const
{
    return m_table ? m_table->rowCount() : 0;
}

void KvPanelWidget::applyPayload(const QJsonObject &payload)
{
    const QString panelId = payload.value(QStringLiteral("panelId")).toString();
    if (!panelId.isEmpty() && panelId != m_panelId) return;

    const QString kind = payload.value(QStringLiteral("kind")).toString();
    if (kind != QLatin1String("kv")) return; // 别把 html 数据塞进表格

    setRows(payload.value(QStringLiteral("rows")).toArray());
}

} // namespace tychat
