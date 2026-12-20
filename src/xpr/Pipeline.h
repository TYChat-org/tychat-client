#pragma once

#include <QJsonObject>
#include <QObject>
#include <QQueue>
#include <QString>
#include <QStringList>

#include <functional>

class QTimer;

namespace xpr {

/**
 * 消息管道：按优先级顺序询问参与插件，合并结果。
 *
 * 设计要点：
 *   - 管道是「同步语义」：一条消息必须等所有中间件处理完才继续。
 *   - 参与者是**独立进程**，跨进程往返不可能做到毫秒级，所以实现上给
 *     单插件 80 ms（Kernel 侧）与调用方指定的总预算（outbound 用 120 ms），
 *     超时按 `pass` 放行——宁可放过一条消息，也不能卡住发送。
 *   - 任一插件返回 `drop` 立即终止；`replace` 替换消息后继续问下一个。
 *   - 超时后到达的回包一律忽略（用 finished 标记守住）。
 *   - **并发请求进入有界 FIFO 队列（上限 4）**；队列满时立即回
 *     `busy=true`（明确拒绝），不再静默按 pass 放行。
 *   - 超时计数/熔断由 PipelineService 管理：连续超时 N 次（默认 3）→ 熔断 M ms（默认 30 s），
 *     冷却期内从参与者中跳过、到期自动恢复；成功回包清零连续计数。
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
        /** 队列已满被拒绝（调用方应提示用户稍后重试，不应发送） */
        bool busy = false;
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

    /** 队列里等待的请求数（诊断用） */
    int pendingCount() const { return m_pending.size(); }

    /** 并发等待队列上限：满则立刻回 busy=true */
    static constexpr int kMaxPending = 4;

    static QString stageName(Stage stage);

private:
    struct Request
    {
        Stage stage = Stage::Outbound;
        QJsonObject message;
        int budgetMs = 0;
        std::function<void(const Result &)> done;
    };

    void startRequest(Stage stage, const QJsonObject &message, int budgetMs,
                      std::function<void(const Result &)> done);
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

    QQueue<Request> m_pending;
};

} // namespace xpr
