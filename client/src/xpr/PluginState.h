#pragma once

namespace xpr {

/**
 * 插件实例的生命周期状态。
 *
 * M0 阶段只登记 Discovered / Validated / Rejected 三种；
 * 其余状态为 M1（受管进程）与 M2（握手）预留，状态迁移只允许发生在 Kernel 内。
 */
enum class PluginState
{
    Discovered,   // 清单已被读取
    Validated,    // 清单校验通过，获得 id
    Disabled,     // 用户禁用（QSettings 或 _disabled_ 前缀）
    Armed,        // 依赖已满足，可启动
    Starting,     // 进程已拉起，等待握手
    Handshaking,  // 握手进行中
    Ready,        // 握手完成，可收发 RPC
    Legacy,       // 进程活着，但没有 RPC 通道（不握手的老插件）
    NeedsRestart, // 运行中插件的清单被改过，需重启才生效
    Stopping,     // 正在优雅退出
    Stopped,      // 已停止（可再次启动）
    Crashed,      // 异常退出
    Failed,       // 熔断：错误次数超限，禁止自动重启
    Removed,      // 目录已消失，实例被摘除
    Rejected,     // 清单非法，永不可用
};

} // namespace xpr
