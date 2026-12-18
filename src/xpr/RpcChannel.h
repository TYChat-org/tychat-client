#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QString>

class QTimer;

namespace xpr {

/**
 * 插件通道上的 NDJSON / JSON-RPC 2.0 编解码器。
 *
 * 只负责「字节流 ↔ 消息对象」，不碰进程、不碰日志、不做业务判断：
 *   - 分帧：按 '\n' 切分，CRLF 容错，单行上限 1 MiB
 *   - 三类入站消息：通知（无 id）、请求（有 id + method）、响应（有 id + result/error）
 *   - 出站请求带本地 id 与超时，超时回 callFailed(-32001)
 *
 * 所有方法都是纯逻辑，可以脱离进程单测。
 */
class RpcChannel : public QObject
{
    Q_OBJECT

public:
    static constexpr int kMaxLineBytes = 1024 * 1024;

    explicit RpcChannel(QObject *parent = nullptr);

    // ---- 编码（返回不含换行的一行 JSON）----
    static QByteArray encodeNotification(const QString &method, const QJsonValue &params = QJsonValue());
    static QByteArray encodeRequest(const QJsonValue &id, const QString &method,
                                    const QJsonValue &params = QJsonValue());
    static QByteArray encodeResult(const QJsonValue &id, const QJsonValue &result);
    static QByteArray encodeError(const QJsonValue &id, int code, const QString &message,
                                  const QJsonObject &data = QJsonObject());

    /**
     * 向插件发请求并登记超时。
     * @returns 本地调用 id（从 1 递增），结果通过 callSucceeded / callFailed 返回
     */
    int call(const QString &method, const QJsonObject &params, int timeoutMs = 10000);

    /** 进程退出/通道关闭时取消全部未完成调用，并逐个发 callFailed（-32004 通道已关闭） */
    void cancelAll();

    // ---- 主动发送（内核 → 插件）----
    void sendNotification(const QString &method, const QJsonValue &params = QJsonValue());
    void sendResult(const QJsonValue &id, const QJsonValue &result = QJsonValue());
    void sendError(const QJsonValue &id, int code, const QString &message,
                   const QJsonObject &data = QJsonObject());

    /** 喂入插件 stdout 的原始字节 */
    void feed(const QByteArray &chunk);

    /** 未完成调用数（测试与诊断用） */
    int pendingCount() const { return int(m_pending.size()); }

signals:
    /** 编码好的一行，由宿主写入插件 stdin（不含换行） */
    void sendLine(const QByteArray &line);

    void notification(const QString &method, const QJsonObject &params);
    void request(const QString &method, const QJsonValue &id, const QJsonObject &params);
    void callSucceeded(int callId, const QJsonValue &result);
    void callFailed(int callId, int code, const QString &message);

    /** 非 JSON 行（交给宿主当日志处理） */
    void nonJsonLine(const QString &line);
    /** 协议级错误（超长帧等） */
    void protocolError(const QString &reason);

private:
    void dispatch(const QJsonObject &object);

    struct Pending
    {
        QTimer *timer = nullptr;
    };

    QHash<QString, Pending> m_pending; // key = JSON id 的字符串形式
    QByteArray m_buffer;
    int m_nextCallId = 1;
};

} // namespace xpr
