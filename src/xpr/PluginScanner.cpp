#include "xpr/PluginScanner.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QMetaObject>
#include <QRunnable>
#include <QSet>
#include <QStringList>
#include <QThread>

#include <functional>

#include "xpr/ManifestValidator.h"

namespace xpr {

namespace {

/**
 * 后台任务：校验单个插件目录。
 * 只做纯 IO/解析；完成后通过 done 回调（队列连接回主线程）交给 PluginScanner。
 */
class DirScanTask : public QRunnable
{
public:
    using Done = std::function<void(int index, const Manifest &manifest, const QString &reason)>;

    DirScanTask(int index, const QString &dir, Done done)
        : m_index(index)
        , m_dir(dir)
        , m_done(std::move(done))
    {
        setAutoDelete(true);
    }

    void run() override
    {
        QString reason;
        const Manifest manifest = validatePluginDir(m_dir, &reason);
        m_done(m_index, manifest, reason);
    }

private:
    int m_index;
    QString m_dir;
    Done m_done;
};

} // namespace

PluginScanner::PluginScanner(QObject *parent)
    : QObject(parent)
{
    // 专用线程池：扫描是 IO 密集，4 线程足以覆盖磁盘并发度
    m_pool = new QThreadPool(this);
    m_pool->setMaxThreadCount(qBound(1, QThread::idealThreadCount(), 4));
}

PluginScanner::~PluginScanner()
{
    if (m_pool) {
        m_pool->clear();           // 丢弃尚未开始的任务
        m_pool->waitForDone(5000); // 等在跑的任务收尾，避免回调打到已析构对象
    }
}

QList<QString> PluginScanner::enumeratePluginDirs(const QString &appDir)
{
    QList<QString> out;

    const QString base = QDir(appDir).absoluteFilePath(QStringLiteral("ExPlugin"));
    QDir dir(base);
    if (!dir.exists()) return out;

    const QFileInfoList subs = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &sub : subs) {
        const QString folderName = sub.fileName();

        // 跳过隐藏目录（含 .backups）与被禁用的插件（目录名加 _disabled_ 前缀）
        if (folderName.startsWith(QLatin1Char('.'))) continue;
        if (folderName.startsWith(QStringLiteral("_disabled_"), Qt::CaseInsensitive)) continue;

        const QString manifest =
            QDir(sub.absoluteFilePath()).absoluteFilePath(QStringLiteral("plugin.json"));
        if (!QFileInfo::exists(manifest)) continue;

        out.append(sub.absoluteFilePath());
    }
    return out;
}

QList<QPair<QString, QString>> removeDependencyCycles(QList<Manifest> *manifests)
{
    QList<QPair<QString, QString>> rejected;
    if (!manifests || manifests->isEmpty()) return rejected;

    QHash<QString, int> color; // 0 未访问 / 1 访问中 / 2 完成
    QSet<QString> cycleIds;
    QStringList stack;
    auto findPtr = [manifests](const QString &id) -> const Manifest * {
        for (const Manifest &m : *manifests) {
            if (m.id == id) return &m;
        }
        return nullptr;
    };

    std::function<void(const QString &)> visit = [&](const QString &id) {
        color[id] = 1;
        stack.append(id);
        if (const Manifest *m = findPtr(id)) {
            for (const QString &dep : m->requiresPlugins) {
                if (findPtr(dep) == nullptr) continue; // 依赖未安装：不算环
                const int c = color.value(dep, 0);
                if (c == 1) {
                    const int idx = stack.indexOf(dep);
                    if (idx >= 0) {
                        for (int i = idx; i < stack.size(); ++i) cycleIds.insert(stack.at(i));
                    }
                } else if (c == 0) {
                    visit(dep);
                }
            }
        }
        stack.removeLast();
        color[id] = 2;
    };

    for (const Manifest &m : *manifests) {
        if (color.value(m.id, 0) == 0) visit(m.id);
    }
    if (cycleIds.isEmpty()) return rejected;

    const QStringList cycleList(cycleIds.constBegin(), cycleIds.constEnd());
    const QString chain = cycleList.join(QStringLiteral(" → "));
    QList<Manifest> kept;
    for (const Manifest &m : *manifests) {
        if (cycleIds.contains(m.id)) {
            rejected.append(qMakePair(m.dir, QStringLiteral("循环依赖：%1").arg(chain)));
        } else {
            kept.append(m);
        }
    }
    *manifests = kept;
    return rejected;
}

void PluginScanner::setDevDirs(const QStringList &dirs)
{
    m_devDirs = dirs;
}

QStringList PluginScanner::devPluginDirs() const
{
    QStringList out;
    QSet<QString> seen;
    for (const QString &raw : m_devDirs) {
        if (raw.trimmed().isEmpty()) continue;
        const QString dir = QDir::cleanPath(QDir(raw).absolutePath());
        // 情况 1：<dir> 本身就是插件目录（直接含 plugin.json）
        if (QFileInfo::exists(QDir(dir).absoluteFilePath(QStringLiteral("plugin.json")))) {
            if (!seen.contains(dir)) {
                seen.insert(dir);
                out.append(dir);
            }
            continue;
        }
        // 情况 2：<dir> 是父目录，子目录里各含 plugin.json
        QDir parent(dir);
        if (!parent.exists()) continue;
        const QFileInfoList subs =
            parent.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QFileInfo &sub : subs) {
            if (sub.fileName().startsWith(QLatin1Char('.'))) continue;
            const QString subDir = QDir::cleanPath(sub.absoluteFilePath());
            if (!QFileInfo::exists(QDir(subDir).absoluteFilePath(QStringLiteral("plugin.json")))) {
                continue;
            }
            if (seen.contains(subDir)) continue;
            seen.insert(subDir);
            out.append(subDir);
        }
    }
    return out;
}

QList<QString> PluginScanner::allPluginDirs(const QString &appDir) const
{
    QList<QString> out;
    QSet<QString> seen;
    auto add = [&out, &seen](const QString &dir) {
        const QString clean = QDir::cleanPath(dir);
        if (clean.isEmpty() || seen.contains(clean)) return;
        seen.insert(clean);
        out.append(clean);
    };
    for (const QString &d : enumeratePluginDirs(appDir)) add(d);
    for (const QString &d : devPluginDirs()) add(d);
    return out;
}

QVector<ScanItem> PluginScanner::scanSync(const QString &appDir)
{
    // 作废进行中的异步扫描：同步调用意味着调用方要立刻拿到结果
    ++m_generation;
    m_scanning = false;
    m_lastAppDir = appDir;

    const QList<QString> dirs = allPluginDirs(appDir);
    QVector<ScanItem> batch(dirs.size());
    for (int i = 0; i < dirs.size(); ++i) {
        batch[i].dir = dirs[i];
        batch[i].manifest = validatePluginDir(dirs[i], &batch[i].reason);
        batch[i].ready = true;
    }
    return batch;
}

void PluginScanner::scanAsync(const QString &appDir)
{
    const int generation = ++m_generation;
    m_lastAppDir = appDir;
    const QList<QString> dirs = allPluginDirs(appDir);

    m_slots.clear();
    m_slots.resize(dirs.size());
    for (int i = 0; i < dirs.size(); ++i) m_slots[i].dir = dirs[i];

    m_pendingCount = dirs.size();
    m_scanning = true;
    emit scanStarted();

    if (dirs.isEmpty()) {
        finishAsyncScan(generation);
        return;
    }

    // 每个目录一个任务，结果按 index 回填，保证合并顺序与目录排序一致
    const QPointer<PluginScanner> self(this);
    for (int i = 0; i < dirs.size(); ++i) {
        m_pool->start(new DirScanTask(
            i, dirs.at(i),
            [self, generation](int index, const Manifest &manifest, const QString &reason) {
                if (!self) return;
                QMetaObject::invokeMethod(
                    self.data(),
                    [self, generation, index, manifest, reason]() {
                        if (self) self->onDirScanned(generation, index, manifest, reason);
                    },
                    Qt::QueuedConnection);
            }));
    }
}

void PluginScanner::onDirScanned(int generation, int index, const Manifest &manifest,
                                 const QString &reason)
{
    if (generation != m_generation) return; // 过期批次，丢弃
    if (index < 0 || index >= m_slots.size()) return;

    m_slots[index].manifest = manifest;
    m_slots[index].reason = reason;
    m_slots[index].ready = true;

    if (--m_pendingCount > 0) return;
    finishAsyncScan(generation);
}

void PluginScanner::finishAsyncScan(int generation)
{
    if (generation != m_generation) return;
    m_scanning = false;
    emit scanned(generation, m_slots);
}

} // namespace xpr
