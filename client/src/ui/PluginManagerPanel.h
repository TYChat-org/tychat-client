#pragma once

#include <QWidget>

#include "core/PluginManager.h"

class QTableWidget;
class QTextBrowser;
class QPushButton;
class QLabel;

namespace tychat {

/**
 * 插件管理面板（内置官方插件 ExPluginManager 的界面）。
 *
 * 提供：
 *   列出  —— 表格展示所有插件
 *   启用/禁用 —— 目录名加 _disabled_ 前缀
 *   备份  —— 复制到 ExPlugin/.backups/<id>-<时间戳>/
 *   还原  —— 从备份列表恢复
 *   删除  —— 删除插件目录
 *   安装  —— 从外部目录导入插件
 *   打开  —— 用资源管理器打开插件目录
 */
class PluginManagerPanel : public QWidget
{
    Q_OBJECT

public:
    explicit PluginManagerPanel(PluginManager *manager, QWidget *parent = nullptr);

    /** 重新扫描并刷新表格 */
    void refresh();

private slots:
    void onSelectionChanged();
    void onToggle();
    void onBackup();
    void onRestore();
    void onDelete();
    void onOpenDir();
    void onInstall();

private:
    void buildUi();
    void updateButtons();
    QString currentPluginDir() const;
    QString currentPluginId() const;
    bool isDisabled(const QString &dirName) const;

    static bool copyDirRecursive(const QString &from, const QString &to);
    static QString pluginBaseDir();

    PluginManager *m_mgr = nullptr;
    QTableWidget *m_table = nullptr;
    QTextBrowser *m_detail = nullptr;
    QLabel *m_hint = nullptr;

    QPushButton *m_refreshBtn = nullptr;
    QPushButton *m_toggleBtn = nullptr;
    QPushButton *m_backupBtn = nullptr;
    QPushButton *m_restoreBtn = nullptr;
    QPushButton *m_deleteBtn = nullptr;
    QPushButton *m_openBtn = nullptr;
    QPushButton *m_installBtn = nullptr;
};

} // namespace tychat
