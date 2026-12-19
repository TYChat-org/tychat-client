#pragma once

#include <QList>
#include <QObject>
#include <QPair>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QThreadPool>
#include <QVector>

#include "xpr/Manifest.h"

namespace xpr {

/** 单个插件目录的扫描结果（同步 scan 与异步 scan 共用） */
struct ScanItem
{
    QString dir;
    Manifest manifest;
    QString reason;
    bool ready = false;
};

/** 从清单列表中移除循环依赖的插件，返回被拒绝项的 {dir, reason}（客户端只做环检测，不强制依赖启动） */
QList<QPair<QString, QString>> removeDependencyCycles(QList<Manifest> *manifests);

/**
 * 插件目录扫描服务（从 Kernel 拆出）：
 *   - 枚举 ExPlugin 下的候选插件目录（跳过隐藏目录与 _disabled_ 前缀）
 *   - 同步 / 异步校验各目录的 plugin.json（并发跑在专用线程池里）
 *   - 只做纯 IO/解析，不碰 Kernel 的对账与运行状态；结果交回 Kernel 编排
 */
class PluginScanner : public QObject
{
    Q_OBJECT

public:
    explicit PluginScanner(QObject *parent = nullptr);
    ~PluginScanner() override;

    static QList<QString> enumeratePluginDirs(const QString &appDir);

    /**
     * 开发者模式（--plugin-dev-dir）：额外直接加载的未打包插件目录。
     * 每项可以是含 plugin.json 的插件目录，或含这种子目录的父目录。
     */
    void setDevDirs(const QStringList &dirs);
    /** 解析后的 dev 插件目录列表（绝对路径去重） */
    QStringList devPluginDirs() const;
    /** 最近一次 scan/scanAsync 使用的 appDir（dev 轮询重扫用） */
    QString lastAppDir() const { return m_lastAppDir; }

    /** 同步扫描：作废进行中的异步扫描，返回全部目录的结果 */
    QVector<ScanItem> scanSync(const QString &appDir);

    /** 异步扫描：立即返回；结果经 scanned(generation, items) 回到主线程 */
    void scanAsync(const QString &appDir);

    bool isScanning() const { return m_scanning; }

signals:
    void scanStarted();
    void scanned(int generation, const QVector<xpr::ScanItem> &items);

private:
    QList<QString> allPluginDirs(const QString &appDir) const;
    void onDirScanned(int generation, int index, const Manifest &manifest, const QString &reason);
    void finishAsyncScan(int generation);

    QThreadPool *m_pool = nullptr;
    int m_generation = 0;
    int m_pendingCount = 0;
    bool m_scanning = false;
    QVector<ScanItem> m_slots;
    QStringList m_devDirs;
    QString m_lastAppDir;
};

} // namespace xpr
