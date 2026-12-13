#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

#include "core/Envelope.h"

namespace tychat {

/**
 * 帧编解码，对应 shared/protocol.md 1.2 节。
 *
 * 帧格式： [uint32 大端长度][UTF-8 JSON]
 *
 * 用法：
 *   发送： socket->write(FrameCodec::encode(env));
 *   接收： for (auto &env : codec.push(socket->readAll())) { ... }
 *          if (codec.error() != FrameCodec::Error::None) { 断开连接 }
 */
class FrameCodec
{
public:
    enum class Error {
        None,
        BadFrame,   // 长度 0、非法 JSON、信封结构不对
        TooLarge,   // 超过 1 MiB
    };

    /** 编码一个信封；失败返回空数组并置 ok=false */
    static QByteArray encode(const Envelope &env, bool *ok = nullptr);

    /**
     * 追加一段字节，返回本次能解出的全部信封。
     * 出错时返回空列表、清空缓冲，并通过 error() 报告原因。
     */
    QList<Envelope> push(const QByteArray &chunk);

    /** 丢弃缓冲 */
    void reset();

    qint64 pendingBytes() const { return m_buf.size(); }

    Error error() const { return m_error; }
    QString errorString() const { return m_errorString; }

private:
    void fail(Error err, const QString &message);

    QByteArray m_buf;
    Error m_error = Error::None;
    QString m_errorString;
};

} // namespace tychat
