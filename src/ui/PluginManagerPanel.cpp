#include "ui/PluginManagerPanel.h"

#include "ui/PluginConfigDialog.h"

#include "ui/PluginTrust.h"
#include "core/PluginPackage.h"
#include "core/PublisherTrust.h"
#include "core/PluginSource.h"
#include "core/Diagnostics.h"

#include <QApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QTextBrowser>
#include <QTextEdit>
#include <QUrl>
#include <QVariant>
#include <QVBoxLayout>

namespace tychat {

namespace {

const QString kDisabledPrefix = QStringLiteral("_disabled_");
const QString kBackupFolder = QStringLiteral(".backups");

/** 生命周期状态 → 面板文案 */
QString stateText(xpr::PluginState state)
{
    switch (state) {
    case xpr::PluginState::Discovered:    return QStringLiteral("已发现");
    case xpr::PluginState::Validated:     return QStringLiteral("已校验");
    case xpr::PluginState::Disabled:      return QStringLiteral("已禁用");
    case xpr::PluginState::Armed:         return QStringLiteral("待启动");
    case xpr::PluginState::Starting:      return QStringLiteral("启动中…");
    case xpr::PluginState::Handshaking:   return QStringLiteral("握手中…");
    case xpr::PluginState::Ready:         return QStringLiteral("运行中");
    case xpr::PluginState::Legacy:        return QStringLiteral("运行中（legacy）");
    case xpr::PluginState::NeedsRestart:  return QStringLiteral("清单已更新，需重启");
    case xpr::PluginState::Stopping:      return QStringLiteral("停止中…");
    case xpr::PluginState::Stopped:       return QStringLiteral("已停止");
    case xpr::PluginState::Crashed:       return QStringLiteral("已崩溃");
    case xpr::PluginState::Failed:        return QStringLiteral("失败");
    case xpr::PluginState::Removed:       return QStringLiteral("已移除");
    case xpr::PluginState::Rejected:      return QStringLiteral("被拒绝");
    }
    return QStringLiteral("未知");
}

} // namespace

PluginManagerPanel::PluginManagerPanel(PluginManager *manager, QWidget *parent)
    : QWidget(parent)
    , m_mgr(manager)
{
    buildUi();
    refresh();

    if (m_mgr) {
        connect(m_mgr, &PluginManager::pluginStateChanged,
                this, &PluginManagerPanel::onPluginStateChanged);
        connect(m_mgr, &PluginManager::pluginLogAppended,
                this, &PluginManagerPanel::onPluginLogAppended);
        connect(m_mgr, &PluginManager::scanFinished,
                this, &PluginManagerPanel::onScanFinished);
    }
}

void PluginManagerPanel::buildUi()
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(8);

    // ---- 表格 ----
    m_table = new QTableWidget(this);
    m_table->setColumnCount(4);
    m_table->setHorizontalHeaderLabels(
        {QStringLiteral("名称"), QStringLiteral("版本"), QStringLiteral("类型"), QStringLiteral("状态")});
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    m_table->verticalHeader()->setVisible(false);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setAlternatingRowColors(true);

    root->addWidget(m_table, 2);

    // ---- 运行控制行（M0.5：受管进程）----
    auto *runRow = new QHBoxLayout();
    m_startBtn = new QPushButton(QStringLiteral("启动"), this);
    m_stopBtn = new QPushButton(QStringLiteral("停止"), this);
    m_restartBtn = new QPushButton(QStringLiteral("重启"), this);
    m_trustBtn = new QPushButton(QStringLiteral("授权管理…"), this);
    m_revokeBtn = new QPushButton(QStringLiteral("撤销信任"), this);
    m_settingsBtn = new QPushButton(QStringLiteral("设置…"), this);
    runRow->addWidget(m_startBtn);
    runRow->addWidget(m_stopBtn);
    runRow->addWidget(m_restartBtn);
    runRow->addWidget(m_trustBtn);
    runRow->addWidget(m_revokeBtn);
    runRow->addWidget(m_settingsBtn);
    runRow->addStretch();
    root->addLayout(runRow);

    // ---- 按钮行 ----
    auto *btnRow1 = new QHBoxLayout();
    m_refreshBtn = new QPushButton(QStringLiteral("刷新"), this);
    m_toggleBtn = new QPushButton(QStringLiteral("禁用"), this);
    m_backupBtn = new QPushButton(QStringLiteral("备份"), this);
    m_restoreBtn = new QPushButton(QStringLiteral("还原"), this);
    btnRow1->addWidget(m_refreshBtn);
    btnRow1->addWidget(m_toggleBtn);
    btnRow1->addWidget(m_backupBtn);
    btnRow1->addWidget(m_restoreBtn);
    btnRow1->addStretch();
    root->addLayout(btnRow1);

    auto *btnRow2 = new QHBoxLayout();
    m_openBtn = new QPushButton(QStringLiteral("打开目录"), this);
    m_installPkgBtn = new QPushButton(QStringLiteral("安装插件包…"), this);
    m_publishersBtn = new QPushButton(QStringLiteral("发布者信任…"), this);
    btnRow2->addWidget(m_openBtn);
    btnRow2->addWidget(m_installPkgBtn);
    btnRow2->addWidget(m_publishersBtn);
    btnRow2->addStretch();
    root->addLayout(btnRow2);

    // ---- 插件源 / 检查更新 / 回滚（§3.5）----
    auto *btnRow3 = new QHBoxLayout();
    m_sourceBtn = new QPushButton(QStringLiteral("插件源…"), this);
    m_checkBtn = new QPushButton(QStringLiteral("检查更新…"), this);
    m_rollbackBtn = new QPushButton(QStringLiteral("回滚上一版"), this);
    m_diagBtn = new QPushButton(QStringLiteral("导出诊断包…"), this);
    btnRow3->addWidget(m_sourceBtn);
    btnRow3->addWidget(m_checkBtn);
    btnRow3->addWidget(m_rollbackBtn);
    btnRow3->addWidget(m_diagBtn);
    btnRow3->addStretch();
    root->addLayout(btnRow3);

    // ---- 详情 ----
    m_detail = new QTextBrowser(this);
    m_detail->setMaximumHeight(150);
    root->addWidget(m_detail, 1);

    // ---- 日志（M0.5：受管进程的输出）----
    m_logView = new QTextEdit(this);
    m_logView->setReadOnly(true);
    m_logView->setMaximumHeight(140);
    m_logView->setPlaceholderText(QStringLiteral("选择插件查看运行日志"));
    root->addWidget(m_logView);

    m_hint = new QLabel(this);
    m_hint->setProperty("role", "dim");
    m_hint->setWordWrap(true);
    root->addWidget(m_hint);

    connect(m_refreshBtn, &QPushButton::clicked, this, &PluginManagerPanel::refresh);
    connect(m_toggleBtn, &QPushButton::clicked, this, &PluginManagerPanel::onToggle);
    connect(m_backupBtn, &QPushButton::clicked, this, &PluginManagerPanel::onBackup);
    connect(m_restoreBtn, &QPushButton::clicked, this, &PluginManagerPanel::onRestore);
    connect(m_openBtn, &QPushButton::clicked, this, &PluginManagerPanel::onOpenDir);
    connect(m_installPkgBtn, &QPushButton::clicked, this, &PluginManagerPanel::onInstallPackage);
    connect(m_publishersBtn, &QPushButton::clicked, this, &PluginManagerPanel::onManagePublishers);
    connect(m_sourceBtn, &QPushButton::clicked, this, &PluginManagerPanel::onPluginSource);
    connect(m_checkBtn, &QPushButton::clicked, this, &PluginManagerPanel::onCheckUpdates);
    connect(m_rollbackBtn, &QPushButton::clicked, this, &PluginManagerPanel::onRollback);
    connect(m_diagBtn, &QPushButton::clicked, this, &PluginManagerPanel::onExportDiagnostics);
    connect(m_startBtn, &QPushButton::clicked, this, &PluginManagerPanel::onStart);
    connect(m_stopBtn, &QPushButton::clicked, this, &PluginManagerPanel::onStop);
    connect(m_restartBtn, &QPushButton::clicked, this, &PluginManagerPanel::onRestart);
    connect(m_trustBtn, &QPushButton::clicked, this, &PluginManagerPanel::onManageTrust);
    connect(m_revokeBtn, &QPushButton::clicked, this, &PluginManagerPanel::onRevokeTrust);
    connect(m_settingsBtn, &QPushButton::clicked, this, &PluginManagerPanel::onSettings);
    connect(m_table, &QTableWidget::itemSelectionChanged, this, &PluginManagerPanel::onSelectionChanged);

    updateButtons();
}

QString PluginManagerPanel::pluginBaseDir()
{
    return PluginManager::pluginDirOf(QCoreApplication::applicationDirPath());
}

void PluginManagerPanel::refresh()
{
    if (!m_mgr) return;

    // 扫描/校验是 IO 密集操作：交给内核在后台线程池里并行做，
    // 面板先给出反馈，等 scanFinished 再重建表格。
    m_hint->setText(QStringLiteral("正在扫描插件…"));
    m_mgr->scanAsync(QCoreApplication::applicationDirPath());
}

void PluginManagerPanel::onScanFinished(int validCount)
{
    Q_UNUSED(validCount);
    rebuildTable();
}

void PluginManagerPanel::rebuildTable()
{
    // 同时把被禁用的插件也列出来（带状态标记）
    QDir base(pluginBaseDir());
    QList<QPair<QString, QString>> disabled; // id/name -> dirName
    const QFileInfoList subs = base.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &sub : subs) {
        const QString name = sub.fileName();
        if (name.startsWith(QLatin1Char('.'))) continue;
        if (!name.startsWith(kDisabledPrefix, Qt::CaseInsensitive)) continue;

        const QString manifest = sub.absoluteFilePath() + QStringLiteral("/plugin.json");
        QString displayName = name.mid(kDisabledPrefix.size());
        if (QFileInfo::exists(manifest)) {
            QFile f(manifest);
            if (f.open(QIODevice::ReadOnly)) {
                const QByteArray raw = f.read(64 * 1024);
                f.close();
                const QJsonDocument doc = QJsonDocument::fromJson(raw);
                if (doc.isObject()) {
                    const QString n = doc.object().value(QStringLiteral("name")).toString();
                    if (!n.isEmpty()) displayName = n;
                }
            }
        }
        disabled.append(qMakePair(displayName, name));
    }

    const QList<PluginInfo> plugins = m_mgr->plugins();

    m_table->setRowCount(plugins.size() + disabled.size());

    int row = 0;
    for (const PluginInfo &p : plugins) {
        m_table->setItem(row, 0, new QTableWidgetItem(p.name));
        m_table->setItem(row, 1, new QTableWidgetItem(p.version));
        m_table->setItem(row, 2, new QTableWidgetItem(p.type));
        m_table->setItem(row, 3, new QTableWidgetItem(stateText(m_mgr->stateOf(p.id))));

        // 第一列存插件目录，供后续操作使用
        m_table->item(row, 0)->setData(Qt::UserRole, p.dir);
        m_table->item(row, 0)->setData(Qt::UserRole + 1, false); // disabled flag
        m_table->item(row, 0)->setData(Qt::UserRole + 2, p.builtin);
        row++;
    }

    for (const auto &d : disabled) {
        m_table->setItem(row, 0, new QTableWidgetItem(d.first));
        m_table->setItem(row, 1, new QTableWidgetItem(QStringLiteral("-")));
        m_table->setItem(row, 2, new QTableWidgetItem(QStringLiteral("-")));
        m_table->setItem(row, 3, new QTableWidgetItem(QStringLiteral("已禁用")));

        m_table->item(row, 0)->setData(Qt::UserRole, base.absoluteFilePath(d.second));
        m_table->item(row, 0)->setData(Qt::UserRole + 1, true);
        m_table->item(row, 0)->setData(Qt::UserRole + 2, false);
        row++;
    }

    m_hint->setText(QStringLiteral("共 %1 个插件（%2 个已启用，%3 个已禁用）。插件目录：%4")
                        .arg(plugins.size() + disabled.size())
                        .arg(plugins.size())
                        .arg(disabled.size())
                        .arg(pluginBaseDir()));

    updateButtons();
}

QString PluginManagerPanel::currentPluginDir() const
{
    const int row = m_table->currentRow();
    if (row < 0) return QString();
    QTableWidgetItem *item = m_table->item(row, 0);
    return item ? item->data(Qt::UserRole).toString() : QString();
}

QString PluginManagerPanel::currentPluginId() const
{
    const QString dir = currentPluginDir();
    if (dir.isEmpty()) return QString();
    return QFileInfo(dir).fileName().remove(kDisabledPrefix, Qt::CaseInsensitive);
}

bool PluginManagerPanel::isDisabled(const QString &dirName) const
{
    return dirName.startsWith(kDisabledPrefix, Qt::CaseInsensitive);
}

void PluginManagerPanel::onSelectionChanged()
{
    const int row = m_table->currentRow();
    if (row < 0) {
        m_detail->clear();
        updateButtons();
        return;
    }

    QTableWidgetItem *firstItem = m_table->item(row, 0);
    if (!firstItem) {
        m_detail->clear();
        updateButtons();
        return;
    }

    const QString dir = currentPluginDir();
    const bool disabled = firstItem->data(Qt::UserRole + 1).toBool();

    QString html;
    html += QStringLiteral("<b>%1</b><br/>").arg(m_table->item(row, 0)->text().toHtmlEscaped());
    html += QStringLiteral("目录：%1<br/>").arg(dir.toHtmlEscaped());
    html += QStringLiteral("状态：%1<br/>").arg(disabled ? QStringLiteral("已禁用（目录名带 _disabled_ 前缀）")
                                                       : QStringLiteral("已启用"));

    if (!disabled) {
        const QString id = currentPluginId();
        html += QStringLiteral("运行：%1<br/>").arg(stateText(m_mgr->stateOf(id)));
        const qint64 pid = m_mgr->pidOf(id);
        if (pid > 0) html += QStringLiteral("PID：%1<br/>").arg(pid);
    }

    const QString manifest = dir + QStringLiteral("/plugin.json");
    if (QFileInfo::exists(manifest)) {
        QFile f(manifest);
        if (f.open(QIODevice::ReadOnly)) {
            const QByteArray raw = f.read(64 * 1024);
            f.close();
            const QJsonDocument doc = QJsonDocument::fromJson(raw);
            if (doc.isObject()) {
                const QJsonObject o = doc.object();
                const QString desc = o.value(QStringLiteral("description")).toString();
                const QString author = o.value(QStringLiteral("author")).toString();
                const QString entry = o.value(QStringLiteral("entry")).toString();
                if (!desc.isEmpty()) html += QStringLiteral("说明：%1<br/>").arg(desc.toHtmlEscaped());
                if (!author.isEmpty()) html += QStringLiteral("作者：%1<br/>").arg(author.toHtmlEscaped());
                if (!entry.isEmpty()) html += QStringLiteral("入口：%1<br/>").arg(entry.toHtmlEscaped());
            }
        }
    }

    m_detail->setHtml(html);
    reloadLog();
    updateButtons();
}

void PluginManagerPanel::onStart()
{
    const PluginInfo info = m_mgr->findById(currentPluginId());
    if (!info.valid) return;

    // M4.5：首次启用（或清单变更）必须由用户确认权限（逐项勾选，未勾选的不授予）
    const xpr::TrustInfo trust = m_mgr->trustInfo(info.id);
    if (trust.needsConfirm()) {
        QStringList selected;
        if (!confirmPluginTrust(this, info, trust.currentHash, trust.changed(), &selected)) {
            m_hint->setText(QStringLiteral("已取消启动：插件未被信任"));
            return;
        }
        m_mgr->trustWithGrants(info.id, selected);
    }

    QString err;
    if (!m_mgr->launch(info, &err)) {
        QMessageBox::warning(this, QStringLiteral("无法启动插件"), err);
        return;
    }
    // 启动是异步的：真正的结果由 pluginStateChanged 回填，
    // 这里不能断言「已启动」，否则崩溃时用户会被误导。
    updateButtons();
}

void PluginManagerPanel::onManageTrust()
{
    const PluginInfo info = m_mgr->findById(currentPluginId());
    if (!info.valid) return;

    const xpr::TrustInfo trust = m_mgr->trustInfo(info.id);
    const QStringList *pre = trust.trusted() ? &trust.grants : nullptr;
    QStringList selected;
    if (!confirmPluginTrust(this, info, trust.currentHash, trust.changed(), &selected, pre,
                            QStringLiteral("保存授权"))) {
        m_hint->setText(QStringLiteral("已取消修改授权"));
        return;
    }
    m_mgr->trustWithGrants(info.id, selected);
    m_hint->setText(QStringLiteral("已更新授权：%1 项（%2）")
                        .arg(selected.size())
                        .arg(selected.isEmpty() ? QStringLiteral("未授予任何权限")
                                                : selected.join(QStringLiteral(", "))));
    updateButtons();
}

void PluginManagerPanel::onRevokeTrust()
{
    const QString id = currentPluginId();
    if (id.isEmpty()) return;
    m_mgr->revokeTrust(id);
    m_hint->setText(QStringLiteral("已撤销信任：下次启动会重新要求确认权限"));
    updateButtons();
}

void PluginManagerPanel::onStop()
{
    const QString id = currentPluginId();
    if (id.isEmpty()) return;
    m_mgr->stop(id);
    updateButtons();
}

void PluginManagerPanel::onRestart()
{
    const QString id = currentPluginId();
    if (id.isEmpty()) return;

    QString err;
    if (!m_mgr->restart(id, &err)) {
        QMessageBox::warning(this, QStringLiteral("无法重启插件"), err);
        return;
    }
    updateButtons();
}

void PluginManagerPanel::onPluginStateChanged(const QString &id, xpr::PluginState state,
                                              const QString &detail)
{
    Q_UNUSED(state);
    Q_UNUSED(detail);

    refreshStateColumn();

    if (currentPluginId() == id) {
        onSelectionChanged(); // 同时刷新详情、日志与按钮
    }
}

void PluginManagerPanel::onPluginLogAppended(const QString &id, const QString &line, bool isError)
{
    if (!m_logView) return;
    if (currentPluginId() != id) return;

    const QString color = isError ? QStringLiteral("#c0392b") : QStringLiteral("#555555");
    m_logView->append(QStringLiteral("<span style=\"color:%1;font-family:Consolas,monospace;\">%2</span>")
                          .arg(color, line.toHtmlEscaped()));
}

void PluginManagerPanel::refreshStateColumn()
{
    for (int row = 0; row < m_table->rowCount(); ++row) {
        QTableWidgetItem *item = m_table->item(row, 0);
        QTableWidgetItem *statusItem = m_table->item(row, 3);
        if (!item || !statusItem) continue;

        if (item->data(Qt::UserRole + 1).toBool()) {
            statusItem->setText(QStringLiteral("已禁用"));
            continue;
        }

        const QString dir = item->data(Qt::UserRole).toString();
        const QString id = QFileInfo(dir).fileName().remove(kDisabledPrefix, Qt::CaseInsensitive);
        statusItem->setText(stateText(m_mgr->stateOf(id)));
    }
}

void PluginManagerPanel::reloadLog()
{
    if (!m_logView) return;
    m_logView->clear();

    const QString id = currentPluginId();
    if (id.isEmpty()) return;

    for (const QString &line : m_mgr->logOf(id)) {
        m_logView->append(line.toHtmlEscaped());
    }
}

void PluginManagerPanel::updateButtons()
{
    const int row = m_table->currentRow();
    QTableWidgetItem *item = (row >= 0) ? m_table->item(row, 0) : nullptr;

    const bool hasSel = (item != nullptr);
    const QString dir = hasSel ? item->data(Qt::UserRole).toString() : QString();
    const bool disabled = hasSel && item->data(Qt::UserRole + 1).toBool();
    const bool builtin = hasSel && item->data(Qt::UserRole + 2).toBool();

    const QString id = hasSel ? currentPluginId() : QString();
    const bool runnable = hasSel && !disabled && !builtin;
    const bool running = runnable && m_mgr->isRunning(id);

    m_toggleBtn->setEnabled(hasSel && !builtin);
    m_toggleBtn->setText(disabled ? QStringLiteral("启用") : QStringLiteral("禁用"));
    m_backupBtn->setEnabled(hasSel);
    m_restoreBtn->setEnabled(true);
    m_openBtn->setEnabled(true);

    m_startBtn->setEnabled(runnable && !running);
    m_stopBtn->setEnabled(runnable && running);
    m_restartBtn->setEnabled(runnable);
    // 授权管理/撤销信任：对非内置、未禁用的插件开放
    m_trustBtn->setEnabled(hasSel && !builtin && !disabled);
    m_revokeBtn->setEnabled(hasSel && !builtin && !disabled);
    const PluginInfo selInfo = hasSel ? m_mgr->findById(id) : PluginInfo();
    m_settingsBtn->setEnabled(hasSel && selInfo.valid && !selInfo.configFields.isEmpty());
}

void PluginManagerPanel::onSettings()
{
    const PluginInfo info = m_mgr->findById(currentPluginId());
    if (!info.valid || info.configFields.isEmpty()) return;
    PluginConfigDialog dlg(info.id, info.name, info.configFields, this);
    if (dlg.exec() == QDialog::Accepted) {
        m_hint->setText(QStringLiteral("已保存「%1」的配置").arg(info.name));
    }
}

void PluginManagerPanel::onToggle()
{
    const QString dir = currentPluginDir();
    if (dir.isEmpty()) return;

    const QFileInfo fi(dir);
    const QString name = fi.fileName();
    const QString parent = fi.absolutePath();

    const bool disabled = isDisabled(name);
    const QString newName = disabled ? name.mid(kDisabledPrefix.size())
                                     : kDisabledPrefix + name;

    const QString newPath = parent + QLatin1Char('/') + newName;

    if (!QDir().rename(dir, newPath)) {
        QMessageBox::warning(this, QStringLiteral("操作失败"),
                             QStringLiteral("无法重命名目录，可能有程序正在使用它。"));
        return;
    }

    refresh();
    m_hint->setText(disabled ? QStringLiteral("已启用插件，重启主程序后生效。")
                             : QStringLiteral("已禁用插件，重启主程序后生效。"));
}

void PluginManagerPanel::onBackup()
{
    const QString dir = currentPluginDir();
    if (dir.isEmpty()) return;

    const QString id = currentPluginId();
    const QString backupRoot = pluginBaseDir() + QLatin1Char('/') + kBackupFolder;
    QDir().mkpath(backupRoot);

    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    const QString dest = backupRoot + QLatin1Char('/') + id + QLatin1Char('-') + stamp;

    if (!copyDirRecursive(dir, dest)) {
        QMessageBox::warning(this, QStringLiteral("备份失败"), QStringLiteral("复制目录时出错：\n") + dest);
        return;
    }

    QMessageBox::information(this, QStringLiteral("备份完成"),
                             QStringLiteral("已备份到：\n") + dest);
}

void PluginManagerPanel::onInstallPackage()
{
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("选择 .xprplugin 插件包"), QString(),
        QStringLiteral("TYChat 插件包 (*.xprplugin)"));
    if (path.isEmpty()) return;

    PluginPackageHeader hdr;
    QString err;
    if (!PluginPackage::readHeader(path, &hdr, &err)) {
        QMessageBox::warning(this, QStringLiteral("安装插件包"),
                             QStringLiteral("无法读取插件包：\n%1").arg(err));
        return;
    }
    if ((hdr.flags & 1u) != 0) {
        QMessageBox::warning(this, QStringLiteral("安装插件包"),
                             QStringLiteral("这是服务端插件包，不能在客户端安装。"));
        return;
    }

    if (hdr.signaturePresent && !hdr.signatureValid) {
        QMessageBox::critical(this, QStringLiteral("签名无效"),
                              QStringLiteral("插件包签名无效（包可能被篡改，或不是该发布者签发的），已拒绝安装。\n\n%1")
                                  .arg(hdr.signatureError));
        return;
    }
    if (!hdr.signaturePresent) {
        QMessageBox box(this);
        box.setIcon(QMessageBox::Warning);
        box.setWindowTitle(QStringLiteral("未签名的插件包"));
        box.setText(QStringLiteral("插件包“%1” %2 未签名，无法验证发布者。\n\n仍要安装吗？")
                        .arg(hdr.pluginName, hdr.pluginVersion));
        box.setInformativeText(QStringLiteral("未签名包可能来自任意来源；仅在信任其来源时继续。"));
        QPushButton *yesBtn = box.addButton(QStringLiteral("仍要安装"), QMessageBox::AcceptRole);
        QPushButton *noBtn = box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
        box.setDefaultButton(noBtn);
        box.setEscapeButton(noBtn);
        box.exec();
        if (box.clickedButton() != yesBtn) return;
    } else if (!PublisherTrust::isTrusted(hdr.publisherKeyId)) {
        QMessageBox box(this);
        box.setIcon(QMessageBox::Question);
        box.setWindowTitle(QStringLiteral("信任此发布者？"));
        box.setText(QStringLiteral("此插件包由尚未信任的发布者签名：\n\n插件：%1 %2\n发布者指纹（keyId）：%3\n公钥：%4")
                        .arg(hdr.pluginName, hdr.pluginVersion, hdr.publisherKeyId, hdr.publisherPublicKeyHex));
        box.setInformativeText(QStringLiteral("信任此发布者后，其签名的后续版本会自动通过（每次仍会校验签名）。"));
        QPushButton *trustBtn = box.addButton(QStringLiteral("信任此发布者并安装"), QMessageBox::AcceptRole);
        QPushButton *onceBtn = box.addButton(QStringLiteral("仅本次安装"), QMessageBox::ActionRole);
        QPushButton *cancelBtn = box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
        Q_UNUSED(onceBtn);
        box.setDefaultButton(trustBtn);
        box.setEscapeButton(cancelBtn);
        box.exec();
        if (box.clickedButton() == cancelBtn) return;
        if (box.clickedButton() == trustBtn) {
            if (!PublisherTrust::trust(hdr.publisherKeyId, hdr.publisherPublicKeyHex)) {
                QMessageBox::warning(this, QStringLiteral("发布者信任"),
                                     QStringLiteral("无法保存发布者信任记录（QSettings 写入失败）。"));
                return;
            }
        }
    }

    const QString base = pluginBaseDir();
    if (QFileInfo::exists(base + QLatin1Char('/') + hdr.pluginId)) {
        QMessageBox box(this);
        box.setIcon(QMessageBox::Question);
        box.setWindowTitle(QStringLiteral("覆盖安装"));
        box.setText(QStringLiteral("插件 %1 已存在。\n覆盖安装会把旧版本备份到 .backups，是否继续？").arg(hdr.pluginId));
        QPushButton *yesBtn = box.addButton(QStringLiteral("覆盖安装"), QMessageBox::AcceptRole);
        QPushButton *noBtn = box.addButton(QStringLiteral("取消"), QMessageBox::RejectRole);
        box.setDefaultButton(noBtn);
        box.setEscapeButton(noBtn);
        box.exec();
        if (box.clickedButton() != yesBtn) return;
    }

    QString id;
    const bool ok = PluginPackage::install(
        path, base, true, &id, &err,
        [this](const QString &pluginId, QString *stopErr) {
            if (m_mgr) m_mgr->stop(pluginId);
            if (stopErr) stopErr->clear();
            return true;
        });
    if (!ok) {
        QMessageBox::warning(this, QStringLiteral("安装插件包失败"), err);
        return;
    }
    if (hdr.signaturePresent && hdr.signatureValid)
        PublisherTrust::rememberPluginPublisher(id, hdr.publisherKeyId);
    m_hint->setText(QStringLiteral("已安装插件包：%1").arg(id));
    refresh();
    QMessageBox::information(this, QStringLiteral("安装完成"),
                             QStringLiteral("插件 %1 已安装到 %2。\n重启 TYChat 后生效。").arg(id, base));
}

void PluginManagerPanel::onManagePublishers()
{
    const auto list = PublisherTrust::list();
    if (list.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("信任的发布者"),
                                 QStringLiteral("还没有信任任何发布者。\n安装带签名的插件包时可以选择“信任此发布者”。"));
        return;
    }
    QStringList items;
    QStringList ids;
    for (const auto &p : list) {
        ids.append(p.first);
        items.append(QStringLiteral("%1   公钥 %2…").arg(p.first, p.second.left(16)));
    }
    bool ok = false;
    const QString pick = QInputDialog::getItem(
        this, QStringLiteral("信任的发布者"),
        QStringLiteral("已信任的发布者（选择一项可撤销信任）："), items, 0, false, &ok);
    if (!ok || pick.isEmpty()) return;
    const int idx = items.indexOf(pick);
    if (idx < 0 || idx >= ids.size()) return;
    const int r = QMessageBox::question(this, QStringLiteral("撤销发布者信任"),
                                        QStringLiteral("撤销对发布者 %1 的信任？\n撤销后，其插件包再安装时会重新询问。").arg(ids.at(idx)),
                                        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (r != QMessageBox::Yes) return;
    PublisherTrust::untrust(ids.at(idx));
    m_hint->setText(QStringLiteral("已撤销发布者信任：%1").arg(ids.at(idx)));
}

void PluginManagerPanel::onPluginSource()
{
    bool ok = false;
    const QString src = QInputDialog::getText(
        this, QStringLiteral("插件源"),
        QStringLiteral("插件源：本地目录（含 index.json）或 http(s) 基地址："),
        QLineEdit::Normal, PluginSource::sourceUrl(), &ok);
    if (!ok) return;
    PluginSource::setSourceUrl(src.trimmed());
    m_hint->setText(src.trimmed().isEmpty()
                        ? QStringLiteral("已清空插件源。")
                        : QStringLiteral("插件源已保存：%1").arg(src.trimmed()));
}

void PluginManagerPanel::onCheckUpdates()
{
    const QString source = PluginSource::sourceUrl();
    if (source.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("检查更新"),
                                 QStringLiteral("还没有设置插件源。请先点「插件源…」填写本地目录或 http(s) 基地址。"));
        return;
    }
    QList<PluginSource::UpdateInfo> list;
    QString err;
    if (!PluginSource::checkUpdates(source, &list, &err)) {
        QMessageBox::warning(this, QStringLiteral("检查更新"),
                             QStringLiteral("检查更新失败：\n%1").arg(err));
        return;
    }
    if (list.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("检查更新"), QStringLiteral("源里没有插件。"));
        return;
    }
    QStringList lines;
    int updatable = 0;
    for (const PluginSource::UpdateInfo &u : list) {
        if (u.hasUpdate) ++updatable;
        lines.append(QStringLiteral("%1 %2：本地 %3 → 源 %4")
                         .arg(u.hasUpdate ? QStringLiteral("可更新") : QStringLiteral("已是最新"),
                              u.id, u.localVersion.isEmpty() ? QStringLiteral("(未安装)") : u.localVersion,
                              u.remoteVersion));
    }
    QMessageBox::information(this, QStringLiteral("检查更新"), lines.join(QStringLiteral("\n")));
    if (updatable == 0) return;
    if (QMessageBox::question(this, QStringLiteral("检查更新"),
                              QStringLiteral("发现 %1 个可更新插件，是否立即从源更新？\n"
                                             "更新前会校验签名与发布者（需已受信任），旧版本备份到 .backups。")
                                  .arg(updatable)) != QMessageBox::Yes) {
        return;
    }
    QStringList done;
    QStringList failed;
    for (const PluginSource::UpdateInfo &u : list) {
        if (!u.hasUpdate) continue;
        QString ver;
        QString e;
        const bool ok = PluginSource::updateFromSource(
            u.id, source, &ver, &e, [this](const QString &pid, QString *) {
                if (m_mgr) m_mgr->stop(pid);
                return true;
            });
        if (ok) done.append(QStringLiteral("%1 → %2").arg(u.id, ver));
        else failed.append(QStringLiteral("%1：%2").arg(u.id, e));
    }
    refresh();
    QString msg = done.isEmpty() ? QString() : QStringLiteral("已更新：\n%1").arg(done.join(QStringLiteral("\n")));
    if (!failed.isEmpty()) {
        if (!msg.isEmpty()) msg += QStringLiteral("\n\n");
        msg += QStringLiteral("失败：\n%1").arg(failed.join(QStringLiteral("\n")));
    }
    QMessageBox::information(this, QStringLiteral("更新结果"), msg);
}

void PluginManagerPanel::onRollback()
{
    const QString id = currentPluginId();
    if (id.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("回滚上一版"), QStringLiteral("请先在列表里选中要回滚的插件。"));
        return;
    }
    const QStringList dirs = QDir(pluginBaseDir() + QStringLiteral("/.backups"))
                                 .entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    QString newest;
    for (const QString &d : dirs) {
        if (d.startsWith(id + QLatin1Char('-'))) newest = d;
    }
    if (newest.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("回滚上一版"),
                                 QStringLiteral("插件 %1 没有可回滚的备份（.backups 里找不到 %1-<时间戳>）。").arg(id));
        return;
    }
    if (QMessageBox::question(this, QStringLiteral("回滚上一版"),
                              QStringLiteral("把插件 %1 回滚到备份：%2？\n当前版本会先备份，随后旧版本目录替换当前插件。")
                                  .arg(id, newest)) != QMessageBox::Yes) {
        return;
    }
    QString ver;
    QString err;
    const bool ok = PluginSource::rollbackPlugin(
        id, &ver, &err, [this](const QString &pid, QString *) {
            if (m_mgr) m_mgr->stop(pid);
            return true;
        });
    if (!ok) {
        QMessageBox::warning(this, QStringLiteral("回滚失败"), err);
        return;
    }
    refresh();
    m_hint->setText(QStringLiteral("已回滚插件：%1 → %2").arg(id, ver));
    QMessageBox::information(this, QStringLiteral("回滚完成"), QStringLiteral("已回滚 %1 → %2").arg(id, ver));
}

void PluginManagerPanel::onExportDiagnostics()
{
    const QString suggested = QDir::home().filePath(
        QStringLiteral("TYChat-diagnostics-%1.zip").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"))));
    const QString path = QFileDialog::getSaveFileName(this, QStringLiteral("导出诊断包"), suggested,
                                                      QStringLiteral("ZIP 诊断包 (*.zip)"));
    if (path.isEmpty()) return;
    QString err;
    if (!Diagnostics::exportBundle(path, m_mgr, &err)) {
        QMessageBox::warning(this, QStringLiteral("导出诊断包"), QStringLiteral("导出失败：\n%1").arg(err));
        return;
    }
    m_hint->setText(QStringLiteral("已导出诊断包：%1").arg(path));
    QMessageBox::information(this, QStringLiteral("导出诊断包"),
                             QStringLiteral("诊断包已导出：\n%1\n\n含 manifest.json（插件清单/指纹/信任状态）、audit.json（权限调用审计）、resources.json（资源峰值）、trace.txt（RPC 追踪）、logs/<插件id>.txt。")
                                 .arg(path));
}

void PluginManagerPanel::onRestore()
{
    const QString backupRoot = pluginBaseDir() + QLatin1Char('/') + kBackupFolder;
    QDir bdir(backupRoot);
    if (!bdir.exists()) {
        QMessageBox::information(this, QStringLiteral("没有备份"),
                                 QStringLiteral("还没有任何备份。先选中插件点「备份」。"));
        return;
    }

    const QStringList entries = bdir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Time);
    if (entries.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("没有备份"), QStringLiteral("备份目录是空的。"));
        return;
    }

    bool ok = false;
    const QString chosen = QInputDialog::getItem(this, QStringLiteral("选择要还原的备份"),
                                                 QStringLiteral("备份列表（最新的在前）："),
                                                 entries, 0, false, &ok);
    if (!ok || chosen.isEmpty()) return;

    const QString backupPath = backupRoot + QLatin1Char('/') + chosen;
    const QString manifest = backupPath + QStringLiteral("/plugin.json");
    if (!QFileInfo::exists(manifest)) {
        QMessageBox::warning(this, QStringLiteral("备份无效"), QStringLiteral("备份里没有 plugin.json"));
        return;
    }

    // 从备份名推出插件 id（格式：<id>-<时间戳>）
    QString id = chosen;
    const int dash = id.lastIndexOf(QLatin1Char('-'));
    const int dash2 = id.lastIndexOf(QLatin1Char('-'), dash - 1);
    if (dash2 > 0) id = id.left(dash2);

    const QString target = pluginBaseDir() + QLatin1Char('/') + id;

    if (QMessageBox::question(this, QStringLiteral("确认还原"),
                              QStringLiteral("将把备份还原到：\n%1\n\n目标目录会被覆盖，继续吗？").arg(target))
        != QMessageBox::Yes) {
        return;
    }

    if (QDir(target).exists()) QDir(target).removeRecursively();
    if (!copyDirRecursive(backupPath, target)) {
        QMessageBox::warning(this, QStringLiteral("还原失败"), QStringLiteral("复制目录时出错。"));
        return;
    }

    refresh();
    m_hint->setText(QStringLiteral("已从备份还原：%1").arg(id));
}

void PluginManagerPanel::onOpenDir()
{
    const QString dir = currentPluginDir();
    const QString target = dir.isEmpty() ? pluginBaseDir() : dir;
    QDir().mkpath(target);
    QDesktopServices::openUrl(QUrl::fromLocalFile(target));
}

bool PluginManagerPanel::copyDirRecursive(const QString &from, const QString &to)
{
    QDir src(from);
    if (!src.exists()) return false;

    if (!QDir().mkpath(to)) return false;

    const QFileInfoList entries = src.entryInfoList(
        QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden);

    for (const QFileInfo &e : entries) {
        const QString dst = to + QLatin1Char('/') + e.fileName();
        if (e.isDir()) {
            if (!copyDirRecursive(e.absoluteFilePath(), dst)) return false;
        } else {
            QFile::remove(dst);
            if (!QFile::copy(e.absoluteFilePath(), dst)) return false;
        }
    }
    return true;
}

} // namespace tychat
