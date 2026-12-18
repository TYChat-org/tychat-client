#pragma once

#include <QDialog>
#include <QList>
#include <QString>

#include "xpr/Manifest.h"

namespace tychat {

/**
 * 按插件的 contributes.configuration schema 自动生成的设置对话框。
 * 读写 QSettings 的 plugins/<id>/<key>（与 HostConfigGet/Set 同一存储路径）。
 * secret 字段在保存时用 DPAPI 加密，显示时解密。
 */
class PluginConfigDialog : public QDialog
{
    Q_OBJECT

public:
    PluginConfigDialog(const QString &pluginId, const QString &pluginTitle,
                       const QList<xpr::ConfigField> &fields, QWidget *parent = nullptr);

    /** 把表单值写回 QSettings（secret 字段经 DPAPI 加密）；成功返回 true */
    bool save();

private:
    struct Row
    {
        xpr::ConfigField field;
        QWidget *editor = nullptr;
    };
    QList<Row> m_rows;
    QString m_pluginId;
};

} // namespace tychat
