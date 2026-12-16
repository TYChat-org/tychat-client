#pragma once

#include <QtGlobal>

/**
 * 协议常量。必须与 server/constants.js 和 shared/protocol.md 第 8 节保持一致。
 * 改动任何一边，另外两边都要同步。
 */

namespace tychat {
namespace proto {

inline constexpr int  kVersion        = 1;
inline constexpr quint16 kDefaultPort = 8418;
inline constexpr quint16 kDiscoveryPort = 47811;
inline constexpr int  kMaxFrameSize   = 1048576; // 1 MiB
inline constexpr int  kPingIntervalMs = 15000;
inline constexpr int  kDeadTimeoutMs  = 45000;
inline constexpr int  kSyncBatchLimit = 100;
inline constexpr int  kSyncBatchMax   = 500;
inline constexpr int  kDiscoveryWaitMs = 1500;
inline constexpr int  kMaxTextLen     = 8000;
inline constexpr int  kMaxNameLen     = 32;

inline constexpr int  kReconnectBackoffCount = 6;
inline constexpr int  kReconnectBackoffMs[kReconnectBackoffCount] = {
    1000, 2000, 4000, 8000, 16000, 30000,
};

namespace MsgType {

inline constexpr auto kHello     = "hello";
inline constexpr auto kWelcome   = "welcome";
inline constexpr auto kAuthJoin  = "auth.join";
inline constexpr auto kAuthOk    = "auth.ok";
inline constexpr auto kAuthErr   = "auth.err";
inline constexpr auto kChatSend  = "chat.send";
inline constexpr auto kChatAck   = "chat.ack";
inline constexpr auto kChatRecv  = "chat.recv";
inline constexpr auto kSyncPull  = "sync.pull";
inline constexpr auto kSyncChunk = "sync.chunk";
inline constexpr auto kPresence  = "presence";
inline constexpr auto kTyping    = "typing";
inline constexpr auto kReadMark  = "read.mark";
inline constexpr auto kPing      = "ping";
inline constexpr auto kPong      = "pong";
inline constexpr auto kError     = "error";

} // namespace MsgType

namespace ErrCode {

inline constexpr int kProtocolMismatch = 1001;
inline constexpr int kBadFrame        = 1002;
inline constexpr int kUnauthorized    = 1003;
inline constexpr int kBadInvite       = 1004;
inline constexpr int kRateLimited     = 1005;
inline constexpr int kNotFound        = 1006;
inline constexpr int kPayloadTooLarge = 1007;
inline constexpr int kNameTaken       = 1008;
inline constexpr int kServerError     = 1009;

// 收到这些错误后服务端会断开；客户端不应立即重连，应提示用户
inline constexpr bool isFatal(int code)
{
    return code == kProtocolMismatch || code == kBadFrame ||
           code == kUnauthorized || code == kPayloadTooLarge;
}

} // namespace ErrCode

namespace Discovery {

inline constexpr auto kPrefix       = "TYCHAT1";
inline constexpr auto kDiscover     = "TYCHAT1|DISCOVER";
inline constexpr auto kAdvertiseTag = "ADVERTISE";

} // namespace Discovery

} // namespace proto
} // namespace tychat
