#include "ui/PluginTrust.h"

#include <QCheckBox>
#include <QDialog>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include "core/PluginManager.h"

namespace tychat {

QString permissionLabel(const QString &permission)
{
    // 带参数的权限（如 net.listen:8418）先取前缀
    const QString key = permission.section(QLatin1Char(':'), 0, 0);

    if (key == QLatin1String("fs.read:plugin")) return QStringLiteral("读取自身插件目录");
    if (key == QLatin1String("net.listen")) return QStringLiteral("在网络上监听端口");
    if (key == QLatin1String("net.connect")) return QStringLiteral("主动连接网络");
    if (key == QLatin1String("chat.read")) return QStringLiteral("读取会话列表与历史消息");
    if (key == QLatin1String("chat.sendAsUser")) return QStringLiteral("以你的身份发送消息");
    if (key == QLatin1String("notify")) return QStringLiteral("弹出桌面通知");
    if (key == QLatin1String("file.transfer")) return QStringLiteral("传输文件（上传 / 下载 / 发送文件）");
    if (key == QLatin1String("process.spawn")) return QStringLiteral("启动子进程");
    if (key == QLatin1String("clipboard")) return QStringLiteral("读写剪贴板");

    if (permission == QLatin1String("fs.read:appdata")) return QStringLiteral("读取插件数据目录");
    if (permission == QLatin1String("fs.write:appdata")) return QStringLiteral("写入插件数据目录");

    return permission;
}

QString formatTrustPrompt(const PluginInfo &plugin, const QString &currentHash, bool changed)
{
    QString html;
    html += QStringLiteral("<b>信任「%1」？</b><br/>").arg(plugin.name.toHtmlEscaped());

    QString meta;
    if (!plugin.version.isEmpty()) meta += QStringLiteral("版本 %1").arg(plugin.version.toHtmlEscaped());
    if (!plugin.author.isEmpty()) {
        if (!meta.isEmpty()) meta += QStringLiteral(" · ");
        meta += QStringLiteral("作者 %1").arg(plugin.author.toHtmlEscaped());
    }
    if (!meta.isEmpty()) html += QStringLiteral("<span style='color:#666'>%1</span><br/>").arg(meta);

    html += QStringLiteral("<br/>");

    if (changed) {
        html += QStringLiteral(
            "<span style='color:#c0392b'>注意：插件的 plugin.json 与上次确认时<b>不一致</b>"
            "（可能升级，也可能被修改）。请重新核对下面的权限。</span><br/><br/>");
    }

    if (plugin.permissions.isEmpty()) {
        html += QStringLiteral("该插件<b>没有申请任何额外权限</b>，只能被动接收事件。<br/>");
    } else {
        html += QStringLiteral("该插件申请以下权限（在下方逐项勾选，未勾选的不会被授予）：<br/><ul>");
        for (const QString &p : plugin.permissions) {
            const QString label = permissionLabel(p);
            if (label == p) {
                html += QStringLiteral("<li>%1</li>").arg(p.toHtmlEscaped());
            } else {
                html += QStringLiteral("<li>%1 <span style='color:#888'>(%2)</span></li>")
                            .arg(label.toHtmlEscaped(), p.toHtmlEscaped());
            }
        }
        html += QStringLiteral("</ul>");
    }

    // 哈希只显示前 16 位：够人眼核对，又不至于把整段塞满
    const QString shortHash = currentHash.left(16);
    html += QStringLiteral("<br/><span style='color:#666'>清单指纹：<code>%1</code>%2</span>")
                .arg(shortHash.toHtmlEscaped(),
                     changed ? QString() : QStringLiteral("（确认后记住）"));

    html += QStringLiteral(
        "<br/><span style='color:#888'>点「信任并启动」只授予下方勾选的权限；"
        "插件清单一旦变化，需要重新确认。</span>");

    return html;
}

bool confirmPluginTrust(QWidget *parent, const PluginInfo &plugin, const QString &currentHash,
                        bool changed, QStringList *selectedPermissions,
                        const QStringList *preselected)
{
    QDialog dlg(parent);
    dlg.setWindowTitle(changed ? QStringLiteral("插件已变更，请重新确认")
                               : QStringLiteral("首次启用插件"));

    auto *layout = new QVBoxLayout(&dlg);

    auto *intro = new QLabel(&dlg);
    intro->setTextFormat(Qt::RichText);
    intro->setWordWrap(true);
    intro->setText(formatTrustPrompt(plugin, currentHash, changed));
    layout->addWidget(intro);

    QList<QCheckBox *> boxes;
    if (!plugin.permissions.isEmpty()) {
        auto *group = new QGroupBox(QStringLiteral("选择要授予的权限（未勾选的不会授予）"), &dlg);
        auto *form = new QVBoxLayout(group);
        for (const QString &p : plugin.permissions) {
            const QString label = permissionLabel(p);
            auto *cb = new QCheckBox(label == p ? p
                                                : QStringLiteral("%1  (%2)").arg(label, p),
                                     group);
            // 默认策略：chat.sendAsUser（以用户身份发消息）默认不勾选，需用户显式勾选；
            // 若传入了已有授权列表（修改授权），则按已有授权预勾选
            const bool checked =
                preselected ? preselected->contains(p) : (p != QLatin1String("chat.sendAsUser"));
            cb->setChecked(checked);
            form->addWidget(cb);
            boxes.append(cb);
        }
        layout->addWidget(group);
    }

    auto *note = new QLabel(
        QStringLiteral(
            "说明：部分权限（fs.read:plugin、net.listen、net.connect、process.spawn、clipboard）"
            "目前仅作声明——进程外插件是独立进程，内核无法阻止它直接访问系统资源；"
            "勾选表示你知情并同意。"),
        &dlg);
    note->setWordWrap(true);
    note->setStyleSheet(QStringLiteral("color:#888;"));
    layout->addWidget(note);

    auto *buttons = new QHBoxLayout();
    buttons->addStretch();
    auto *cancel = new QPushButton(QStringLiteral("取消"), &dlg);
    auto *accept = new QPushButton(QStringLiteral("信任并启动"), &dlg);
    accept->setDefault(true);
    buttons->addWidget(cancel);
    buttons->addWidget(accept);
    layout->addLayout(buttons);

    QObject::connect(accept, &QPushButton::clicked, &dlg, &QDialog::accept);
    QObject::connect(cancel, &QPushButton::clicked, &dlg, &QDialog::reject);

    if (dlg.exec() != QDialog::Accepted) return false;

    if (selectedPermissions) {
        selectedPermissions->clear();
        for (int i = 0; i < boxes.size() && i < plugin.permissions.size(); ++i) {
            if (boxes.at(i)->isChecked()) selectedPermissions->append(plugin.permissions.at(i));
        }
    }
    return true;
}

bool confirmPluginTrust(QWidget *parent, const PluginInfo &plugin, const QString &currentHash,
                        bool changed)
{
    return confirmPluginTrust(parent, plugin, currentHash, changed, nullptr, nullptr);
}

} // namespace tychat
