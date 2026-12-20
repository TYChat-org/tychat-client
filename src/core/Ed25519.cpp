// Ed25519 签名验证（只验签，不签名/不生成密钥）。
// 5x51-bit limb 域运算 + 扩展坐标点运算；SHA-512 用 Qt 自带 QCryptographicHash。

#include "core/Ed25519.h"

#include <QCryptographicHash>

#include <cstdint>
#include <cstring>

namespace tychat {

namespace {

// ---- 域常量 ----
const int64_t kMask51 = (1LL << 51) - 1;

// d = -121665 / 121666 mod p；I = 2^((p-1)/4) mod p（p = 2^255 - 19）
const int64_t kDlimbs[5] = {0x34dca135978a3LL, 0x1a8283b156ebdLL, 0x5e7a26001c029LL, 0x739c663a03cbbLL, 0x52036cee2b6ffLL};
const int64_t kIlimbs[5] = {0x61b274a0ea0b0LL, 0xd5a5fc8f189dLL, 0x7ef5e9cbd0c60LL, 0x78595a6804c9eLL, 0x2b8324804fc1dLL};

struct Fe
{
    int64_t v[5];
};

Fe feZero()
{
    Fe f = {{0, 0, 0, 0, 0}};
    return f;
}

Fe feOne()
{
    Fe f = {{1, 0, 0, 0, 0}};
    return f;
}

Fe feFromLimbs(const int64_t limbs[5])
{
    Fe f;
    for (int i = 0; i < 5; ++i) f.v[i] = limbs[i];
    return f;
}

const Fe kD = feFromLimbs(kDlimbs);
const Fe kI = feFromLimbs(kIlimbs);

void feNorm(Fe &h)
{
    for (int pass = 0; pass < 6; ++pass) {
        for (int i = 0; i < 4; ++i) {
            const int64_t c = h.v[i] >> 51;
            h.v[i] -= c << 51;
            h.v[i + 1] += c;
        }
        const int64_t c = h.v[4] >> 51;
        h.v[4] -= c << 51;
        h.v[0] += 19 * c;
        const int64_t c2 = h.v[0] >> 51;
        h.v[0] -= c2 << 51;
        h.v[1] += c2;
    }
}

void feAdd(Fe &h, const Fe &a, const Fe &b)
{
    for (int i = 0; i < 5; ++i) h.v[i] = a.v[i] + b.v[i];
    feNorm(h);
}

void feSub(Fe &h, const Fe &a, const Fe &b)
{
    for (int i = 0; i < 5; ++i) h.v[i] = a.v[i] - b.v[i];
    feNorm(h);
}

void feNeg(Fe &h, const Fe &a)
{
    const Fe z = feZero();
    feSub(h, z, a);
}

void feMul(Fe &h, const Fe &f, const Fe &g)
{
    const int64_t f0 = f.v[0], f1 = f.v[1], f2 = f.v[2], f3 = f.v[3], f4 = f.v[4];
    const int64_t g0 = g.v[0], g1 = g.v[1], g2 = g.v[2], g3 = g.v[3], g4 = g.v[4];
    const int64_t g1_19 = 19 * g1, g2_19 = 19 * g2, g3_19 = 19 * g3, g4_19 = 19 * g4;

    unsigned __int128 t0 = (unsigned __int128)(uint64_t)f0 * (uint64_t)g0
                         + (unsigned __int128)(uint64_t)f1 * (uint64_t)g4_19
                         + (unsigned __int128)(uint64_t)f2 * (uint64_t)g3_19
                         + (unsigned __int128)(uint64_t)f3 * (uint64_t)g2_19
                         + (unsigned __int128)(uint64_t)f4 * (uint64_t)g1_19;
    unsigned __int128 t1 = (unsigned __int128)(uint64_t)f0 * (uint64_t)g1
                         + (unsigned __int128)(uint64_t)f1 * (uint64_t)g0
                         + (unsigned __int128)(uint64_t)f2 * (uint64_t)g4_19
                         + (unsigned __int128)(uint64_t)f3 * (uint64_t)g3_19
                         + (unsigned __int128)(uint64_t)f4 * (uint64_t)g2_19;
    unsigned __int128 t2 = (unsigned __int128)(uint64_t)f0 * (uint64_t)g2
                         + (unsigned __int128)(uint64_t)f1 * (uint64_t)g1
                         + (unsigned __int128)(uint64_t)f2 * (uint64_t)g0
                         + (unsigned __int128)(uint64_t)f3 * (uint64_t)g4_19
                         + (unsigned __int128)(uint64_t)f4 * (uint64_t)g3_19;
    unsigned __int128 t3 = (unsigned __int128)(uint64_t)f0 * (uint64_t)g3
                         + (unsigned __int128)(uint64_t)f1 * (uint64_t)g2
                         + (unsigned __int128)(uint64_t)f2 * (uint64_t)g1
                         + (unsigned __int128)(uint64_t)f3 * (uint64_t)g0
                         + (unsigned __int128)(uint64_t)f4 * (uint64_t)g4_19;
    unsigned __int128 t4 = (unsigned __int128)(uint64_t)f0 * (uint64_t)g4
                         + (unsigned __int128)(uint64_t)f1 * (uint64_t)g3
                         + (unsigned __int128)(uint64_t)f2 * (uint64_t)g2
                         + (unsigned __int128)(uint64_t)f3 * (uint64_t)g1
                         + (unsigned __int128)(uint64_t)f4 * (uint64_t)g0;

    uint64_t s0 = (uint64_t)t0 & (uint64_t)kMask51;
    t1 += t0 >> 51;
    uint64_t s1 = (uint64_t)t1 & (uint64_t)kMask51;
    t2 += t1 >> 51;
    uint64_t s2 = (uint64_t)t2 & (uint64_t)kMask51;
    t3 += t2 >> 51;
    uint64_t s3 = (uint64_t)t3 & (uint64_t)kMask51;
    t4 += t3 >> 51;
    uint64_t s4 = (uint64_t)t4 & (uint64_t)kMask51;
    s0 += 19 * (uint64_t)(t4 >> 51);
    const uint64_t c = s0 >> 51;
    s0 &= (uint64_t)kMask51;
    s1 += c;

    h.v[0] = (int64_t)s0;
    h.v[1] = (int64_t)s1;
    h.v[2] = (int64_t)s2;
    h.v[3] = (int64_t)s3;
    h.v[4] = (int64_t)s4;
    feNorm(h);
}

void feSq(Fe &h, const Fe &a)
{
    feMul(h, a, a);
}

void fePow(Fe &out, const Fe &a, const uint8_t e[32])
{
    Fe r = feOne();
    Fe b = a;
    for (int i = 0; i < 255; ++i) {
        if ((e[i >> 3] >> (i & 7)) & 1) feMul(r, r, b);
        feSq(b, b);
    }
    out = r;
}

void feInvert(Fe &out, const Fe &a)
{
    uint8_t e[32];
    std::memset(e, 0xFF, 32);
    e[0] = 0xEB; // p - 2 = 2^255 - 21
    e[31] = 0x7F;
    fePow(out, a, e);
}

void fePowP3d8(Fe &out, const Fe &a)
{
    uint8_t e[32];
    std::memset(e, 0xFF, 32);
    e[0] = 0xFE; // (p + 3) / 8 = 2^252 - 2
    e[31] = 0x0F;
    fePow(out, a, e);
}

uint64_t loadLe64(const uint8_t *p)
{
    uint64_t r = 0;
    for (int i = 7; i >= 0; --i) r = (r << 8) | p[i];
    return r;
}

void feFromBytes(Fe &h, const uint8_t s[32])
{
    h.v[0] = (int64_t)(loadLe64(s) & (uint64_t)kMask51);
    h.v[1] = (int64_t)((loadLe64(s + 6) >> 3) & (uint64_t)kMask51);
    h.v[2] = (int64_t)((loadLe64(s + 12) >> 6) & (uint64_t)kMask51);
    h.v[3] = (int64_t)((loadLe64(s + 19) >> 1) & (uint64_t)kMask51);
    h.v[4] = (int64_t)((loadLe64(s + 24) >> 12) & (uint64_t)kMask51);
}

bool feLessThanP(const Fe &a)
{
    static const int64_t p[5] = {kMask51 - 18, kMask51, kMask51, kMask51, kMask51};
    for (int i = 4; i >= 0; --i) {
        if (a.v[i] < p[i]) return true;
        if (a.v[i] > p[i]) return false;
    }
    return false;
}

bool feIsZero(const Fe &a)
{
    Fe t = a;
    feNorm(t);
    bool allZero = true;
    for (int i = 0; i < 5; ++i) if (t.v[i] != 0) allZero = false;
    if (allZero) return true;
    // 规范化后可能等于 p 的 limb 表示（2^255 - 19）
    return t.v[0] == kMask51 - 18 && t.v[1] == kMask51 && t.v[2] == kMask51
        && t.v[3] == kMask51 && t.v[4] == kMask51;
}

bool feEqual(const Fe &a, const Fe &b)
{
    Fe d;
    feSub(d, a, b);
    return feIsZero(d);
}

struct Ge
{
    Fe X, Y, Z, T;
};

Ge geIdentity()
{
    Ge g;
    g.X = feZero();
    g.Y = feOne();
    g.Z = feOne();
    g.T = feZero();
    return g;
}

void geAdd(Ge &r, const Ge &p, const Ge &q)
{
    const Fe two = feFromLimbs((const int64_t[5]){2, 0, 0, 0, 0});
    Fe a, b, c, d, e, f, g, h, t;

    feSub(a, p.Y, p.X);
    feSub(t, q.Y, q.X);
    feMul(a, a, t);

    feAdd(b, p.Y, p.X);
    feAdd(t, q.Y, q.X);
    feMul(b, b, t);

    feMul(c, p.T, q.T);
    feMul(c, c, kD);
    feMul(c, c, two);

    feMul(d, p.Z, q.Z);
    feMul(d, d, two);

    feSub(e, b, a);
    feSub(f, d, c);
    feAdd(g, d, c);
    feAdd(h, b, a);

    Ge out;
    feMul(out.X, e, f);
    feMul(out.Y, g, h);
    feMul(out.Z, f, g);
    feMul(out.T, e, h);
    r = out;
}

void geScalarMul(Ge &r, const Ge &p, const uint8_t *scalar, int scalarBytes)
{
    Ge q = geIdentity();
    Ge addend = p;
    const int bits = scalarBytes * 8;
    for (int i = 0; i < bits; ++i) {
        if ((scalar[i >> 3] >> (i & 7)) & 1) {
            Ge tmp;
            geAdd(tmp, q, addend);
            q = tmp;
        }
        Ge dbl;
        geAdd(dbl, addend, addend);
        addend = dbl;
    }
    r = q;
}

bool geEqual(const Ge &a, const Ge &b)
{
    Fe t1, t2;
    feMul(t1, a.X, b.Z);
    feMul(t2, b.X, a.Z);
    if (!feEqual(t1, t2)) return false;
    feMul(t1, a.Y, b.Z);
    feMul(t2, b.Y, a.Z);
    return feEqual(t1, t2);
}

// 解码 32 字节压缩点：y 为低 255 位，最高位是 x 的符号位。
bool geDecode(Ge &out, const uint8_t enc[32])
{
    const bool sign = (enc[31] >> 7) != 0;
    uint8_t yb[32];
    std::memcpy(yb, enc, 32);
    yb[31] &= 0x7F;

    Fe y;
    feFromBytes(y, yb);
    if (!feLessThanP(y)) return false; // y >= p 非法

    Fe y2, u, v, vinv, xx, x, x2;
    feSq(y2, y);
    const Fe one = feOne();
    feSub(u, y2, one);
    feMul(v, kD, y2);
    feAdd(v, v, one);
    feInvert(vinv, v);
    feMul(xx, u, vinv);
    fePowP3d8(x, xx);
    feSq(x2, x);
    if (!feEqual(x2, xx)) {
        feMul(x, x, kI);
        feSq(x2, x);
        if (!feEqual(x2, xx)) return false;
    }
    if (feIsZero(x) && sign) return false;
    const int xOdd = x.v[0] & 1;
    if (xOdd != (sign ? 1 : 0)) feNeg(x, x);

    out.X = x;
    out.Y = y;
    out.Z = feOne();
    feMul(out.T, x, y);
    return true;
}

bool scalarLessThanL(const uint8_t s[32])
{
    static const uint8_t kL[32] = {
        0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58,
        0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0x4d, 0x14,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10};
    for (int i = 31; i >= 0; --i) {
        if (s[i] < kL[i]) return true;
        if (s[i] > kL[i]) return false;
    }
    return false; // s == L
}

bool basePoint(Ge &out)
{
    uint8_t enc[32];
    enc[0] = 0x58;
    for (int i = 1; i < 32; ++i) enc[i] = 0x66;
    return geDecode(out, enc);
}

} // namespace

bool ed25519Verify(const QByteArray &publicKey, const QByteArray &message, const QByteArray &signature)
{
    if (publicKey.size() != 32 || signature.size() != 64) return false;

    const uint8_t *pub = reinterpret_cast<const uint8_t *>(publicKey.constData());
    const uint8_t *sig = reinterpret_cast<const uint8_t *>(signature.constData());

    Ge A;
    if (!geDecode(A, pub)) return false;
    Ge R;
    if (!geDecode(R, sig)) return false;

    const uint8_t *sBytes = sig + 32;
    if (!scalarLessThanL(sBytes)) return false;

    Ge B;
    if (!basePoint(B)) return false;

    QByteArray hashInput;
    hashInput.reserve(64 + message.size());
    hashInput.append(signature.constData(), 32); // R
    hashInput.append(publicKey);                 // A
    hashInput.append(message);                   // M
    const QByteArray digest = QCryptographicHash::hash(hashInput, QCryptographicHash::Sha512);
    if (digest.size() != 64) return false;

    Ge lhs;
    geScalarMul(lhs, B, sBytes, 32);
    Ge hA;
    geScalarMul(hA, A, reinterpret_cast<const uint8_t *>(digest.constData()), 64);
    Ge rhs;
    geAdd(rhs, R, hA);
    return geEqual(lhs, rhs);
}

} // namespace tychat
