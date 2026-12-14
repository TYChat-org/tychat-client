#pragma once

#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>

class QTimer;

namespace xpr {

/**
 * 消息管道：按优先级顺序询问参与插件，合并结果。
 *
 * 设计要点（对应评审 P0-4）：
 *   - 管道是「同步语义」：一条消息必须等所有中间件处理完才继续。
 *   - 但参与者是**独立进程**，跨进程同步往返不可能做到 16 ms，
 *     所以实现上给一个总预算（调用方指定，outbound 用 120 ms），
 *     超时按 `pass` 放行——宁可放过一条消息，也不能卡住发送。
 *   - 任一插件返回 `drop` 立即终止；`replace` 替换消息后继续问下一个。
 *   - 超时后到达的回包一律忽略（用 finished 标记守住）。
 *
 * 参与者与调用方式由外部注入，因此本类可以脱离进程/内核单测。
 */
class Pipeline : public QObject
{
    Q_OBJECT

public:
    enum class Stage
    {
        Inbound,
        Outbound,
    };

    enum class Action
    {
        Pass,
        Drop,
        Replace,
    };

    struct Result
    {
        Action action = Action::Pass;
        QJsonObject message;
        QString decidedBy; // 做出最终决定的插件（空表示没人处理）
        bool timedOut = false;
    };

    /** 返回该阶段按优先级排好序的参与插件 id */
    using ParticipantProvider = std::function<QStringList(Stage)>;

    /** 向一个插件发起处理请求；插件回包后调用 callback（超时也要回调空对象） */
    using Invoker = std::function<void(const QString &pluginId, Stage stage,
                                       const QJsonObject &message,
                                       std::function<void(const QJsonObject &response)> callback)>;

    explicit Pipeline(QObject *parent = nullptr);

    void setParticipantProvider(ParticipantProvider provider);
    void setInvoker(Invoker invoker);

    /**
     * 执行一次管道。
     * @param budgetMs 总预算；到期按 pass 放行
     * @param done 结果回调（只调用一次）
     */
    void run(Stage stage, const QJsonObject &message, int budgetMs,
             std::function<void(const Result &)> done);

    bool isBusy() const { return m_running; }

    static QString stageName(Stage stage);

private:
    void finish(const Result &result);
    void step();

    ParticipantProvider m_provider;
    Invoker m_invoker;
    QTimer *m_budget = nullptr;

    bool m_running = false;
    Stage m_stage = Stage::Outbound;
    QJsonObject m_message;
    QStringList m_queue;
    int m_index = 0;
    Result m_result;
    std::function<void(const Result &)> m_done;
};

} // namespace xpr
