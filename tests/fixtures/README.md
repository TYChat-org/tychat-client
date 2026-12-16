# 客户端测试夹具

`tests/test_rpc.cpp` 的端到端用例在本仓内自包含运行所需的副本：

- `pingpong/main.cjs`：最小 PingPong 插件（裸 XPR 协议，对应 `tychat-plugin-sdk` 仓的 `examples/PingPong`）
- `sdk/xpr.cjs`：XPR JS SDK 副本（对应 `tychat-plugin-sdk` 仓的 `xpr.cjs`）

解析顺序：环境变量（`TYCHAT_PINGPONG_PLUGIN` / `TYCHAT_SDK_XPR`）→ 本夹具。
伞仓 `tychat` 的 `scripts/check-fixtures.mjs` 会校验夹具与 `tychat-plugin-sdk` 仓正式文件的同步。
