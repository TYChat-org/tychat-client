#include "core/FrameCodec.h"

#include <QJsonDocument>
#include <QJsonParseError>
#include <QtEndian>

#include <cstring>

#include "core/Protocol.h"

namespace tychat {

QByteArray FrameCodec::encode(const Envelope &env, bool *ok)
{
    if (ok) *ok = false;

    const QByteArray body = QJsonDocument(env.toJson()).toJson(QJsonDocument::Compact);
    if (body.isEmpty() || body.size() > proto::kMaxFrameSize) return QByteArray();

    QByteArray frame;
    frame.resize(4 + body.size());
    qToBigEndian<quint32>(static_cast<quint32>(body.size()), reinterpret_cast<uchar *>(frame.data()));
    std::memcpy(frame.data() + 4, body.constData(), size_t(body.size()));

    if (ok) *ok = true;
    return frame;
}

void FrameCodec::fail(Error err, const QString &message)
{
    m_error = err;
    m_errorString = message;
    m_buf.clear();
}

QList<Envelope> FrameCodec::push(const QByteArray &chunk)
{
    QList<Envelope> out;
    m_buf.append(chunk);

    while (m_buf.size() >= 4) {
        const quint32 len = qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(m_buf.constData()));

        if (len == 0) {
            fail(Error::BadFrame, QStringLiteral("帧长度为 0"));
            return {};
        }
        if (len > static_cast<quint32>(proto::kMaxFrameSize)) {
            fail(Error::TooLarge,
                 QStringLiteral("帧长度 %1 超过上限 %2").arg(len).arg(proto::kMaxFrameSize));
            return {};
        }
        if (static_cast<quint32>(m_buf.size()) < 4u + len) {
            break; // 半包，等下一批
        }

        const QByteArray payload = m_buf.mid(4, static_cast<int>(len));
        m_buf.remove(0, 4 + static_cast<int>(len));

        QJsonParseError perr{};
        const QJsonDocument doc = QJsonDocument::fromJson(payload, &perr);
        if (perr.error != QJsonParseError::NoError) {
            fail(Error::BadFrame, QStringLiteral("JSON 解析失败: %1").arg(perr.errorString()));
            return {};
        }
        if (!doc.isObject()) {
            fail(Error::BadFrame, QStringLiteral("帧负载不是 JSON 对象"));
            return {};
        }

        bool envOk = false;
        Envelope env = Envelope::fromJson(doc.object(), &envOk);
        if (!envOk) {
            fail(Error::BadFrame, QStringLiteral("信封结构非法"));
            return {};
        }
        out.append(std::move(env));
    }

    return out;
}

void FrameCodec::reset()
{
    m_buf.clear();
    m_error = Error::None;
    m_errorString.clear();
}

} // namespace tychat
