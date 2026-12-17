#include "xpr/EventBus.h"

#include <QDateTime>
#include <QTimer>

namespace xpr {

EventBus::EventBus(QObject *parent)
    : QObject(parent)
{
}

void EventBus::subscribe(const QString &pluginId, const QStringList &topics)
{
    if (pluginId.isEmpty()) return;

    // 覆盖式：先清掉旧订阅，避免清单变更后残留
    unsubscribe(pluginId);

    QSet<QString> set;
    for (const QString &t : topics) {
        if (t.isEmpty()) continue;
        set.insert(t);
        m_pluginsByTopic[t].insert(pluginId);
    }
    if (!set.isEmpty()) {
        m_topicsByPlugin.insert(pluginId, set);
        // 粘性事件补发：晚于事件发生才完成订阅的插件也能获知（如 AppReady）
        for (const QString &t : set) {
            const auto sit = m_sticky.constFind(t);
            if (sit != m_sticky.constEnd()) enqueue(t, sit.value(), pluginId);
        }
    }
}

void EventBus::unsubscribe(const QString &pluginId)
{
    const auto it = m_topicsByPlugin.find(pluginId);
    if (it == m_topicsByPlugin.end()) return;

    for (const QString &topic : it.value()) {
        auto pit = m_pluginsByTopic.find(topic);
        if (pit == m_pluginsByTopic.end()) continue;
        pit.value().remove(pluginId);
        if (pit.value().isEmpty()) m_pluginsByTopic.erase(pit);
    }
    m_topicsByPlugin.erase(it);
}

bool EventBus::isSubscribed(const QString &pluginId, const QString &topic) const
{
    const auto it = m_topicsByPlugin.constFind(pluginId);
    return it != m_topicsByPlugin.constEnd() && it.value().contains(topic);
}

QStringList EventBus::subscribersOf(const QString &topic) const
{
    return QStringList(m_pluginsByTopic.value(topic).values());
}

void EventBus::publish(const QString &topic, const QJsonObject &payload)
{
    if (topic.isEmpty()) return;
    if (!m_pluginsByTopic.contains(topic)) return; // 没人订阅，直接丢弃
    enqueue(topic, payload);
}

void EventBus::publishSticky(const QString &topic, const QJsonObject &payload)
{
    if (topic.isEmpty()) return;
    m_sticky.insert(topic, payload);
    publish(topic, payload);
}

void EventBus::enqueue(const QString &topic, const QJsonObject &payload,
                       const QString &target)
{
    if (m_queue.size() >= kMaxQueued) {
        m_queue.removeFirst(); // 丢最旧：宁可缺事件，也不让主线程被队列拖住
        ++m_dropped;
        // 不再静默：首次及每 100 次丢弃记一条 warning
        if (m_dropped == 1 || m_dropped % 100 == 0) {
            qWarning("[xpr] EventBus 事件队列已满（上限 %d），丢弃最旧事件；累计丢弃 %d",
                     int(kMaxQueued), int(m_dropped));
        }
    }

    Event ev;
    ev.topic = topic;
    ev.payload = payload;
    ev.ts = QDateTime::currentMSecsSinceEpoch();
    ev.target = target;
    m_queue.append(ev);

    if (!m_flushScheduled) {
        m_flushScheduled = true;
        QTimer::singleShot(0, this, &EventBus::flush);
    }
}

void EventBus::flushNow()
{
    flush();
}

void EventBus::flush()
{
    m_flushScheduled = false;
    if (m_queue.isEmpty()) return;

    // 取走当前队列再派发：派发过程中新产生的事件留到下一轮，避免无限重入
    const QVector<Event> pending = m_queue;
    m_queue.clear();

    for (const Event &ev : pending) {
        const auto it = m_pluginsByTopic.constFind(ev.topic);
        if (it == m_pluginsByTopic.constEnd()) continue;

        // 定向事件（粘性补发）：只投给指定插件，且投递时该插件仍订阅该主题
        if (!ev.target.isEmpty()) {
            if (it.value().contains(ev.target)) emit deliver(ev.target, ev.topic, ev.payload);
            continue;
        }

        for (const QString &pluginId : it.value()) {
            emit deliver(pluginId, ev.topic, ev.payload);
        }
    }
}

} // namespace xpr
