#pragma once

#include <QByteArray>

namespace tychat {

/**
 * Ed25519 签名验证（RFC 8032 §5.1.7），与 sdk/xprpack.cjs 和安装器 C# 实现同一算法。
 * publicKey 32 字节 raw、signature 64 字节（R || S）、message 任意长度字节。
 */
bool ed25519Verify(const QByteArray &publicKey, const QByteArray &message, const QByteArray &signature);

} // namespace tychat
