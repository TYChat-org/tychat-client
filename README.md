# tychat-client

TYChat 桌面客户端：Qt 6.8.3（MinGW）/ C++17，以及进程外插件内核（XPR 客户端）。

## 目录

| 路径 | 说明 |
|---|---|
| `src/core/` | 协议、网络、UDP 发现、会话模型、文件传输、`.xprplugin` 包解析 |
| `src/ui/` | 登录、主窗口、气泡、成员列表、插件管理面板 |
| `src/xpr/` | XPR 插件内核：进程宿主、RPC、事件总线、管道、信任 |
| `src/main.cpp` | 入口 |
| `tests/` | 单元测试与端到端测试（`tests/fixtures/` 为测试夹具） |
| `tools/` | `probe` / `filetest` / `backend` 三个辅助工具 |
| `resources/` | 图标、清单、Qt 资源 |
| `scripts/build-client.ps1` | 构建入口（不依赖 CMake；脚本自动处理含中文路径的 MinGW 问题） |
| `docs/plugin-kernel-v1.md` | 客户端插件内核设计与里程碑 |
| `third_party/tychat-protocol` | git submodule：XPR 契约头 `shared/plugin-api.h` 等 |

插件契约（RPC 方法 / 事件 / 权限 / 槽位）见 protocol 仓的 `docs/plugin-api.md`：
<https://github.com/TYChat-org/tychat-protocol>。

## 环境

- Windows + PowerShell 7（`pwsh`）
- Qt 6.8.3 MinGW 套件（默认 `D:\Qt\6.8.3\mingw_64`）与配套 MinGW（默认 `D:\Qt\Tools\mingw1310_64`）
- 构建脚本可通过 `-QtDir` / `-MingwDir` 指定路径

```powershell
git clone --recursive https://github.com/TYChat-org/tychat-client.git
cd tychat-client
# 若克隆时没带 --recursive：
git submodule update --init --recursive
```

## 构建与测试

```powershell
# 客户端
pwsh -NoProfile -File scripts/build-client.ps1

# 协议/内核测试（生成 build/client/bin/tychat-tests.exe）
pwsh -NoProfile -File scripts/build-client.ps1 -Test
$env:QT_PLUGIN_PATH = 'D:\Qt\6.8.3\mingw_64\plugins'
build\client\bin\tychat-tests.exe

# 工具：probe（默认）/ filetest / backend
pwsh -NoProfile -File scripts/build-client.ps1 -Tool
pwsh -NoProfile -File scripts/build-client.ps1 -Tool -ToolName filetest
pwsh -NoProfile -File scripts/build-client.ps1 -Backend
```

- 共享契约头默认取 `third_party/tychat-protocol/shared`，可用 `-SharedDir` 覆盖。
- 端到端测试默认用 `tests/fixtures/` 夹具；可用环境变量 `TYCHAT_PINGPONG_PLUGIN` /
  `TYCHAT_SDK_XPR` 指向其他插件脚本 / SDK 副本。
- 依赖打包产物的测试会读取 `TYCHAT_DIST_DIR`（默认 `<仓根>/dist`，需含 `TYChat/`、`TYChat-Hub-Plugin/`
  与 `TYChat-Hub-Plugin.xprplugin`）；伞仓 `scripts/acceptance.ps1` 会把它指向伞仓的 `dist/`。
- 从本仓构建出的产物（`tychat.exe`、`tychat-tests.exe`、`TYChat-backend.exe` 等）由伞仓
  `tychat` 的 `scripts/package.ps1` 打包成便携目录与安装器。

## License

GPL-3.0-or-later，详见 [LICENSE](LICENSE)。
