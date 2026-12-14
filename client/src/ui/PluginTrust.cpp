#include "ui/PluginTrust.h"

#include <QMessageBox>
#include <QPushButton>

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
        html += QStringLiteral("该插件将获得以下权限：<br/><ul>");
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
        "<br/><span style='color:#888'>点「信任并启动」即表示你同意授予上述权限；"
        "插件清单一旦变化，需要重新确认。</span>");

    return html;
}

bool confirmPluginTrust(QWidget *parent, const PluginInfo &plugin, const QString &currentHash,
                        bool changed)
{
    QMessageBox box(parent);
    box.setWindowTitle(changed ? QStringLiteral("插件已变更，请重新确认")
                               : QStringLiteral("首次启用插件"));
    box.setIcon(QMessageBox::Warning);
    box.setTextFormat(Qt::RichText);
    box.setText(formatTrustPrompt(plugin, currentHash, changed));

    QPushButton *accept = box.addButton(QStringLiteral("信任并启动"), QMessageBox::AcceptRole);
    box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
    box.setDefaultButton(accept);

    box.exec();
    return box.clickedButton() == accept;
}

} // namespace tychat
