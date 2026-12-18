#include "xpr/RpcChannel.h"

#include <QList>

#include <QJsonDocument>
#include <QJsonParseError>
#include <QTimer>

#include "plugin-api.h"

namespace xpr {

namespace {

QByteArray toLine(const QJsonObject &o)
{
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

} // namespace

RpcChannel::RpcChannel(QObject *parent)
    : QObject(parent)
{
}

QByteArray RpcChannel::encodeNotification(const QString &method, const QJsonValue &params)
{
    QJsonObject o;
    o.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
    o.insert(QStringLiteral("method"), method);
    if (!params.isUndefined()) o.insert(QStringLiteral("params"), params);
    return toLine(o);
}

QByteArray RpcChannel::encodeRequest(const QJsonValue &id, const QString &method,
                                     const QJsonValue &params)
{
    QJsonObject o;
    o.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
    o.insert(QStringLiteral("id"), id);
    o.insert(QStringLiteral("method"), method);
    if (!params.isUndefined()) o.insert(QStringLiteral("params"), params);
    return toLine(o);
}

QByteArray RpcChannel::encodeResult(const QJsonValue &id, const QJsonValue &result)
{
    QJsonObject o;
    o.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
    o.insert(QStringLiteral("id"), id);
    o.insert(QStringLiteral("result"), result);
    return toLine(o);
}

QByteArray RpcChannel::encodeError(const QJsonValue &id, int code, const QString &message,
                                   const QJsonObject &data)
{
    QJsonObject err;
    err.insert(QStringLiteral("code"), code);
    err.insert(QStringLiteral("message"), message);
    // 权限类错误带 data.required（所需权限名），插件可据此提示用户勾选
    if (!data.isEmpty()) err.insert(QStringLiteral("data"), data);

    QJsonObject o;
    o.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
    o.insert(QStringLiteral("id"), id);
    o.insert(QStringLiteral("error"), err);
    return toLine(o);
}

int RpcChannel::call(const QString &method, const QJsonObject &params, int timeoutMs)
{
    const int callId = m_nextCallId++;
    const QJsonValue id(callId);

    auto *timer = new QTimer(this);
    timer->setSingleShot(true);

    Pending pending;
    pending.timer = timer;
    m_pending.insert(QString::number(callId), pending);

    connect(timer, &QTimer::timeout, this, [this, callId] {
        const QString key = QString::number(callId);
        auto it = m_pending.find(key);
        if (it == m_pending.end()) return;
        if (it.value().timer) it.value().timer->deleteLater();
        m_pending.erase(it);
        emit callFailed(callId, errors::kTimeout, QStringLiteral("timeout"));
    });
    timer->start(timeoutMs);

    emit sendLine(encodeRequest(id, method, params));
    return callId;
}

void RpcChannel::cancelAll()
{
    if (m_pending.isEmpty()) return;

    // 先收集并清空待回包表，再逐个发 callFailed：让 Kernel 的调用表（管道/ping）
    // 立刻收到结果并清理，不再依赖 callId 复用覆盖（评审遗留项）
    QList<int> ids;
    for (auto it = m_pending.constBegin(); it != m_pending.constEnd(); ++it) {
        ids.append(it.key().toInt());
        if (it.value().timer) {
            it.value().timer->stop();
            it.value().timer->deleteLater();
        }
    }
    m_pending.clear();
    for (int id : ids) {
        emit callFailed(id, errors::kInvalidState, QStringLiteral("通道已关闭，调用已取消"));
    }
}

void RpcChannel::sendNotification(const QString &method, const QJsonValue &params)
{
    emit sendLine(encodeNotification(method, params));
}

void RpcChannel::sendResult(const QJsonValue &id, const QJsonValue &result)
{
    emit sendLine(encodeResult(id, result));
}

void RpcChannel::sendError(const QJsonValue &id, int code, const QString &message,
                           const QJsonObject &data)
{
    emit sendLine(encodeError(id, code, message, data));
}

void RpcChannel::feed(const QByteArray &chunk)
{
    m_buffer.append(chunk);

    int nl = -1;
    while ((nl = m_buffer.indexOf('\n')) >= 0) {
        QByteArray line = m_buffer.left(nl);
        m_buffer.remove(0, nl + 1);

        if (line.endsWith('\r')) line.chop(1);
        if (line.isEmpty()) continue;

        if (line.size() > kMaxLineBytes) {
            emit protocolError(QStringLiteral("单行超过 1 MiB，已丢弃"));
            continue;
        }

        QJsonParseError err{};
        const QJsonDocument doc = QJsonDocument::fromJson(line, &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject()) {
            // stdout 上混入非协议输出：当日志收，不判错
            emit nonJsonLine(QString::fromUtf8(line));
            continue;
        }

        dispatch(doc.object());
    }

    // 长时间收不到换行：直接判协议错误，避免无界增长
    if (m_buffer.size() > kMaxLineBytes) {
        emit protocolError(QStringLiteral("单行超过 1 MiB 且没有换行，已清空缓冲"));
        m_buffer.clear();
    }
}

void RpcChannel::dispatch(const QJsonObject &object)
{
    const bool hasId = object.contains(QStringLiteral("id"));
    const QString method = object.value(QStringLiteral("method")).toString();

    // ---- 响应：hasId && (result | error) ----
    if (hasId && (object.contains(QStringLiteral("result"))
                  || object.contains(QStringLiteral("error")))) {
        const QString key = object.value(QStringLiteral("id")).toVariant().toString();
        auto it = m_pending.find(key);
        if (it == m_pending.end()) return;

        if (it.value().timer) {
            it.value().timer->stop();
            it.value().timer->deleteLater();
        }
        m_pending.erase(it);

        const int callId = key.toInt();
        if (object.contains(QStringLiteral("error"))) {
            const QJsonObject e = object.value(QStringLiteral("error")).toObject();
            emit callFailed(callId, e.value(QStringLiteral("code")).toInt(),
                            e.value(QStringLiteral("message")).toString());
        } else {
            emit callSucceeded(callId, object.value(QStringLiteral("result")));
        }
        return;
    }

    // ---- 请求：hasId && method ----
    if (hasId && !method.isEmpty()) {
        emit request(method, object.value(QStringLiteral("id")),
                     object.value(QStringLiteral("params")).toObject());
        return;
    }

    // ---- 通知：只有 method ----
    if (!method.isEmpty()) {
        emit notification(method, object.value(QStringLiteral("params")).toObject());
    }
}

} // namespace xpr
