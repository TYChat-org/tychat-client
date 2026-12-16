# 客户端测试夹具

这些文件是测试用副本（夹具），让 `client/` 在拆成独立仓库后测试仍能自包含运行：

- `pingpong/main.cjs` ← `examples/ExPlugin/PingPong/main.cjs`
- `sdk/xpr.cjs` ← `sdk/node/xpr.cjs`

同步规则：
- 拆仓前必须与正式文件逐字节一致，由 `node scripts/check-fixtures.mjs` 校验；
- 改正式文件后记得同步副本（或直接重跑 `check-fixtures.mjs` 看报错）；
- `test_rpc.cpp` 解析顺序：环境变量（`TYCHAT_PINGPONG_PLUGIN` / `TYCHAT_SDK_XPR`）→
  仓内正式路径 → 本夹具。
