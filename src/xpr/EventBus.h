#pragma once

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

namespace xpr {

/**
 * 事件总线。
 *
 * 设计要点（对应评审 P0-4）：
 *   - 发布是**非阻塞入队**，主线程开销 < 1 ms；
 *   - 派发在下一轮事件循环里做，避免插件回调期间重入主窗口逻辑；
 *   - 只投递给订阅了该主题的插件（未订阅 = 一条都不发）；
 *   - 队列有上限，超限丢最旧并计入丢弃计数。
 *
 * 总线不关心 payload 内容，也不做白名单投影——投影在发布方完成，
 * 保证插件契约与协议结构解耦。
 */
class EventBus : public QObject
{
    Q_OBJECT

public:
    explicit EventBus(QObject *parent = nullptr);

    /** 设置某插件的订阅集合（覆盖式） */
    void subscribe(const QString &pluginId, const QStringList &topics);

    /** 插件停止/卸载时调用，之后不再收到任何事件 */
    void unsubscribe(const QString &pluginId);

    bool isSubscribed(const QString &pluginId, const QString &topic) const;
    QStringList subscribersOf(const QString &topic) const;
    int subscriberCount() const { return int(m_pluginsByTopic.size()); }

    /** 入队一条事件；真正的投递发生在下一个事件循环周期 */
    void publish(const QString &topic, const QJsonObject &payload);

    /**
     * 发布粘性事件：记住最新 payload 并照常投递当前订阅者；
     * 之后才 subscribe 该主题的插件在订阅生效时补收一次（用于 AppReady 这类状态事实）。
     * 非粘性事件不保留、不补发。
     */
    void publishSticky(const QString &topic, const QJsonObject &payload);

    /** 某主题是否已有粘性事件 */
    bool hasSticky(const QString &topic) const { return m_sticky.contains(topic); }

    /** 立即投递队列（测试与退出时用） */
    void flushNow();

    /** 因队列溢出被丢弃的事件数 */
    quint64 droppedCount() const { return m_dropped; }

    static constexpr int kMaxQueued = 512;

signals:
    /** 某插件应收到一条事件（由 Kernel 编码成 HostEvent 写入通道） */
    void deliver(const QString &pluginId, const QString &topic, const QJsonObject &payload);

private slots:
    void flush();

private:
    /** 入队一条事件；target 非空时只投递给该插件（粘性补发），为空按主题广播 */
    void enqueue(const QString &topic, const QJsonObject &payload,
                 const QString &target = QString());

    struct Event
    {
        QString topic;
        QJsonObject payload;
        qint64 ts = 0;
        QString target;
    };

    QHash<QString, QSet<QString>> m_topicsByPlugin;
    QHash<QString, QSet<QString>> m_pluginsByTopic;
    QVector<Event> m_queue;
    /** 粘性事件的最新 payload（按主题保存） */
    QHash<QString, QJsonObject> m_sticky;
    bool m_flushScheduled = false;
    quint64 m_dropped = 0;
};

} // namespace xpr
