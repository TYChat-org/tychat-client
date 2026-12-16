#include "xpr/Pipeline.h"

#include <QTimer>

namespace xpr {

Pipeline::Pipeline(QObject *parent)
    : QObject(parent)
{
    m_budget = new QTimer(this);
    m_budget->setSingleShot(true);
}

QString Pipeline::stageName(Stage stage)
{
    return stage == Stage::Inbound ? QStringLiteral("inbound") : QStringLiteral("outbound");
}

void Pipeline::setParticipantProvider(ParticipantProvider provider)
{
    m_provider = std::move(provider);
}

void Pipeline::setInvoker(Invoker invoker)
{
    m_invoker = std::move(invoker);
}

void Pipeline::run(Stage stage, const QJsonObject &message, int budgetMs,
                   std::function<void(const Result &)> done)
{
    if (m_running) {
        // 并发请求进入有界 FIFO 队列；队列满时明确拒绝（busy=true），不再静默按 pass 放行
        if (m_pending.size() >= kMaxPending) {
            Result rejected;
            rejected.message = message;
            rejected.busy = true;
            if (done) done(rejected);
            return;
        }
        m_pending.enqueue(Request{ stage, message, budgetMs, std::move(done) });
        return;
    }

    startRequest(stage, message, budgetMs, std::move(done));
}

void Pipeline::startRequest(Stage stage, const QJsonObject &message, int budgetMs,
                            std::function<void(const Result &)> done)
{
    m_running = true;
    m_stage = stage;
    m_message = message;
    m_index = 0;
    m_done = std::move(done);

    m_result = Result();
    m_result.message = message;

    m_queue = m_provider ? m_provider(stage) : QStringList();

    if (m_queue.isEmpty() || !m_invoker) {
        finish(m_result);
        return;
    }

    if (budgetMs > 0) {
        m_budget->disconnect();
        connect(m_budget, &QTimer::timeout, this, [this] {
            if (!m_running) return;
            m_result.timedOut = true;
            m_result.action = Action::Pass; // 超时放行，绝不阻塞发送
            finish(m_result);
        });
        m_budget->start(budgetMs);
    }

    step();
}

void Pipeline::step()
{
    if (!m_running) return;

    if (m_index >= m_queue.size()) {
        finish(m_result);
        return;
    }

    const QString pluginId = m_queue.at(m_index);
    const int generation = m_index;

    m_invoker(pluginId, m_stage, m_message,
              [this, pluginId, generation](const QJsonObject &response) {
                  if (!m_running) return;        // 已超时或已被 drop 终止
                  if (generation != m_index) return; // 过期回包

                  const QString action = response.value(QStringLiteral("action")).toString();
                  if (action == QLatin1String("drop")) {
                      m_result.action = Action::Drop;
                      m_result.decidedBy = pluginId;
                      finish(m_result);
                      return;
                  }

                  if (action == QLatin1String("replace")) {
                      const QJsonObject replacement =
                          response.value(QStringLiteral("message")).toObject();
                      if (!replacement.isEmpty()) {
                          m_message = replacement;
                          m_result.message = replacement;
                          m_result.action = Action::Replace;
                          m_result.decidedBy = pluginId;
                      }
                  }
                  // pass 或无法识别的动作：继续问下一个

                  ++m_index;
                  step();
              });
}

void Pipeline::finish(const Result &result)
{
    if (!m_running) return;
    m_running = false;
    if (m_budget) m_budget->stop();

    m_queue.clear();
    m_index = 0;

    auto done = m_done;
    m_done = nullptr;

    // 先取出队列里的下一条，再回调调用方：回调里同步发起的新请求会排到队尾
    bool hasNext = !m_pending.isEmpty();
    Request next;
    if (hasNext) next = m_pending.dequeue();

    if (done) done(result);

    if (!hasNext) return;
    if (m_running) {
        // done 回调里又启动了新的请求（重入）：把取出的下一条放回队首
        m_pending.prepend(std::move(next));
        return;
    }
    startRequest(next.stage, next.message, next.budgetMs, std::move(next.done));
}

} // namespace xpr
