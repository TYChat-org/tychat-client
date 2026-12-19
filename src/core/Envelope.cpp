#include "core/Envelope.h"

#include <QDateTime>
#include <QRandomGenerator>

namespace tychat {

namespace {

bool isJsonInteger(const QJsonValue &v)
{
    if (!v.isDouble()) return false;
    const double d = v.toDouble();
    return d == static_cast<double>(static_cast<qint64>(d));
}

} // namespace

Envelope Envelope::fromJson(const QJsonObject &obj, bool *ok)
{
    if (ok) *ok = false;

    Envelope env;

    const QJsonValue typeVal = obj.value(QStringLiteral("type"));
    if (!typeVal.isString()) return env;
    env.type = typeVal.toString();
    if (env.type.isEmpty()) return env;

    const QJsonValue idVal = obj.value(QStringLiteral("id"));
    if (!idVal.isString()) return env;
    env.id = idVal.toString();
    if (env.id.isEmpty() || env.id.size() > 128) return env;

    const QJsonValue seqVal = obj.value(QStringLiteral("seq"));
    if (!isJsonInteger(seqVal)) return env;
    env.seq = seqVal.toInteger(0);
    if (env.seq < 0) return env;

    const QJsonValue tsVal = obj.value(QStringLiteral("ts"));
    if (!isJsonInteger(tsVal)) return env;
    env.ts = tsVal.toInteger(0);

    const QJsonValue fromVal = obj.value(QStringLiteral("from"));
    if (!fromVal.isString()) return env;
    env.from = fromVal.toString();

    const QJsonValue toVal = obj.value(QStringLiteral("to"));
    if (!toVal.isString()) return env;
    env.to = toVal.toString();

    const QJsonValue bodyVal = obj.value(QStringLiteral("body"));
    if (bodyVal.isUndefined()) {
        env.body = QJsonObject();
    } else if (bodyVal.isObject()) {
        env.body = bodyVal.toObject();
    } else {
        return env;
    }

    const QJsonValue replyVal = obj.value(QStringLiteral("reply_to"));
    if (replyVal.isString()) env.replyTo = replyVal.toString();

    const QJsonValue viaVal = obj.value(QStringLiteral("via"));
    if (viaVal.isString()) env.via = viaVal.toString();

    if (ok) *ok = true;
    return env;
}

QJsonObject Envelope::toJson() const
{
    QJsonObject obj;
    obj.insert(QStringLiteral("id"), id);
    obj.insert(QStringLiteral("type"), type);
    obj.insert(QStringLiteral("ts"), double(ts));
    obj.insert(QStringLiteral("seq"), double(seq));
    obj.insert(QStringLiteral("from"), from);
    obj.insert(QStringLiteral("to"), to);
    obj.insert(QStringLiteral("body"), body);
    if (!replyTo.isEmpty()) obj.insert(QStringLiteral("reply_to"), replyTo);
    if (!via.isEmpty()) obj.insert(QStringLiteral("via"), via);
    return obj;
}

Envelope Envelope::make(const QString &type,
                        const QString &from,
                        const QString &to,
                        const QJsonObject &body,
                        qint64 seq)
{
    Envelope env;
    env.id = newId();
    env.type = type;
    env.ts = QDateTime::currentMSecsSinceEpoch();
    env.seq = seq;
    env.from = from;
    env.to = to;
    env.body = body;
    return env;
}

QString Envelope::newId()
{
    quint8 bytes[16];

    const quint64 ms = static_cast<quint64>(QDateTime::currentMSecsSinceEpoch());
    for (int i = 0; i < 6; ++i) {
        bytes[5 - i] = static_cast<quint8>((ms >> (8 * i)) & 0xff);
    }

    QRandomGenerator *rng = QRandomGenerator::system();
    for (int i = 6; i < 16; ++i) {
        bytes[i] = static_cast<quint8>(rng->bounded(256));
    }

    bytes[6] = static_cast<quint8>((bytes[6] & 0x0f) | 0x70); // version 7
    bytes[8] = static_cast<quint8>((bytes[8] & 0x3f) | 0x80); // variant RFC4122

    static constexpr char kHex[] = "0123456789abcdef";
    QString out;
    out.reserve(36);
    for (int i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) out.append(QLatin1Char('-'));
        out.append(QLatin1Char(kHex[(bytes[i] >> 4) & 0x0f]));
        out.append(QLatin1Char(kHex[bytes[i] & 0x0f]));
    }
    return out;
}

bool Envelope::isChannelTarget(const QString &to)
{
    return to.startsWith(QLatin1Char('#'));
}

bool Envelope::isUserTarget(const QString &to)
{
    return to.startsWith(QLatin1String("u_"));
}

QString Envelope::dmChannelId(const QString &a, const QString &b)
{
    const QString &lo = (a < b) ? a : b;
    const QString &hi = (a < b) ? b : a;
    return QStringLiteral("dm:") + lo + QLatin1Char(':') + hi;
}

QString Envelope::displayNameOf(const QString &channelId)
{
    if (channelId.startsWith(QLatin1Char('#'))) return channelId.mid(1);
    if (channelId.startsWith(QLatin1String("dm:"))) return QStringLiteral("私聊");
    return channelId;
}

} // namespace tychat
