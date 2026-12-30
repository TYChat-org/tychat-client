# 插件内核重构方案（XPR · apiVersion 1）

> 状态：**已实施（M0–M6 全部落地，2026-12-14）**
> 代码在 `client/src/xpr/`，随 `tychat.exe` 构建；本文各里程碑小节标注了实际交付内容与未做项。
>
> **时效说明（2026-12-21）**：本文按里程碑追加，前文「未做/待补」仅代表当时状态；后续已覆盖的项包括 HostPanelPull/HostUiAction 派发、via 跨端、requires.plugins 强制、目录内容指纹信任、Kernel 拆出服务（但 Kernel.cpp 仍约 1074 行 > 600 红线）、消息右键动作、消息卡片（只读+交互）、渲染装饰与专属绘制、插件源/更新/回滚、审计落盘与诊断包。状态以各节「2026-12-21 更新」注记与 `docs/xpr-roadmap.md` 为准。
> 目标版本：TYChat 0.2.0 / 插件契约 apiVersion = 1
> 一句话：**主程序收缩为内核，其余全部以「贡献能力」的方式由插件接入。**

---

## 1. 命名

框架定名 **XPR**（e**X**plugin **P**lugin **R**untime），中文读作「小破核」也行。

| 层 | 名称 | 说明 |
|---|---|---|
| 插件根目录 | `ExPlugin/` | **保持不变**。NSIS 安装器、Hub 安装器、已装用户的目录路径都写死了它，改名要迁移三处且会破坏存量安装 |
| 框架/内核名 | **XPR** | 命名空间 `xpr::`，头文件 `xpr/*.h` |
| 契约版本 | `XPR_API = 1` | 整数，写在 `plugin.json` 的 `apiVersion` |
| 运行时组件 | `xpr::Kernel` / `xpr::EventBus` / `xpr::ProcessHost` … | 类名不带前缀，靠命名空间区分 |

**为什么不用 ExHost / ExKernel**：`ExPlugin` 已经占了 `Ex` 前缀且是目录名，再叫 `ExHost` 会出现「ExPlugin 里装着 ExHost」的绕口；XPR 是独立缩写，能直接承载「契约版本」语义（`XPR_API`），也便于写进文档与日志（`[xpr] plugin hub -> ready`）。

---

## 2. 设计原则（五条硬约束）

1. **内核不知道业务。** 内核代码里不允许出现「会话」「未读」「邀请码」「气泡」这类词，只允许出现「事件」「能力」「槽位」「实例」。
2. **清单是数据，不是代码。** 加载插件不执行任何插件代码；执行必须先过校验、权限、用户同意。
3. **一切贡献可撤销。** 任何能力/槽位/订阅的注册，都必须能在插件崩溃、禁用、卸载时干净回滚，不留悬挂指针与孤儿菜单项。
4. **事件只描述事实，不描述期望。** 发 `ChatMessageInbound`，不发 `请过滤敏感词`。
5. **契约优先于实现。** `apiVersion` 的兼容规则先写进文档再写代码，任何破坏性变更必须升版本号。

---

## 3. 现状 → 目标

| 维度 | 现在（v1 插件体系） | 目标（XPR） |
|---|---|---|
| 插件形态 | 目录 + `plugin.json` + 一个可执行文件 | 受管实例：有状态机、有日志、有 pid、能停能重启 |
| 启动 | `QProcess::startDetached()`，启动即失联 | `QProcess` 受管 + NDJSON 双向通道 |
| 主程序→插件 | 仅命令行参数 | 事件推送（订阅制）+ 管道调用 + 生命周期控制 |
| 插件→主程序 | **无通道** | JSON-RPC：日志、通知、发消息、读会话、改面板、写配置 |
| UI 注入 | 硬编码 `if (panel.type == "plugin-manager")` | 渲染器注册表，`type → 工厂函数` 查表 |
| 类型 | 硬编码枚举 `server`/`tool`/`builtin`；`tool` 没有专用入口（只能靠自声明 `ui.menu` 被手动启动） | 能力声明（capabilities），类型仅作兼容映射 |
| 事件 | 无 | `EventBus`，13 个主题，订阅式精准派发 |
| 消息流 | `MainWindow::onMessageAppended` 直连模型 | 出站/入站中间件链，插件可插 |
| 权限 | 仅路径穿越防护 | 权限集合 + 首次启用确认 + 签名校验 |
| 版本 | 无协商（文档明说「将来可增加」） | `apiVersion` 握手，缺失按 1 处理并标记 legacy |

---

## 4. 内核边界：留什么、搬什么

### 4.1 内核保留（不可插件化）

| 项 | 理由 |
|---|---|
| 窗口壳 `QMainWindow`、布局骨架 | 插件化布局会引入递归宿主，收益为零 |
| TCP 帧编解码 / 重连状态机 | 与协议一一对应，是唯一的通信底座；插件化后任何插件都能踢掉别人的连接 |
| `EventBus`、`Registry`、`SlotRegistry`、`Pipeline` | 内核本体 |
| `PluginHost`（进程管理、RPC、日志、权限） | 内核本体 |
| 插件管理面板（自举为「内置插件贡献的渲染器」） | 入口必须由内核保证存在，否则插件全坏时用户无法修复 |
| 文件传输客户端 `FileClient` | ✅ 2026-12-29 彻底外移：主程序删除 `FileClient`、内置附件按钮、双击下载、`HostFileUpload/Download` 代理与 `FileUploaded/FileProgress` 发布；上传/下载全由 `TYChatFileTransfer` 插件实现（工具条「文件」/ `/file`、右键「保存文件到…」、入站自动下载），宿主只留 `HostFileService/Pick/SendAsMessage` |

> **`Kernel` 的写操作边界（硬规定）**：Kernel 只读文件系统——扫描、校验、读清单。
> 安装/删除/备份/改名一律由 `ExPluginManager` 面板或其 RPC 完成。
> Kernel 唯一的写操作是 `QSettings` 里的启用与信任记录。
> 有了这条，第 15 节的「600 行红线」才有可执行含义。

### 4.2 从 `MainWindow` 外移（改由贡献驱动）

| 现有硬编码 | 位置 | 外移方式 |
|---|---|---|
| 「服务」菜单构建 | `setupPluginMenu()` | `slot:MenuServices` 槽位，内置贡献 + 插件贡献合并 |
| 面板 if 分支 | `setupPluginPanels()` 第 430 行 | `PanelRendererRegistry` 查表 |
| 新消息通知策略 | `notifyNewMessage()` | 发 `ChatMessageInbound`，内置 `core.notify` 插件订阅后决定是否弹 |
| 插件启动动作 | `runPluginMenuAction("launch")` | `Kernel::start(id)`，菜单变为 `action: "plugin.start"` |
| 「打开插件目录」 | 写死在 `MainWindow` | 内置插件 `ExPluginManager` 的菜单贡献 |
| 主题 | `Theme::instance()` 写死三套 | `contributes.themes` + `ThemeChanged`（v2） |

### 4.3 明确**不**外移（防止过度设计）

会话列表控件、气泡委托、成员列表、输入框——这些是 Qt Widget 的高耦合区，进程外插件无法安全贡献，v1 只允许通过**事件 + 数据**影响它们（例如插件往消息里注入「已加密」标记由主程序渲染），不允许插件直接换 widget。

> 结论：**收益来自「事件与管道」，不来自「widget 搬家」。** 不要为了对称而把 UI 拆碎。

---

## 5. 模块与目录

```
client/src/xpr/
├── Kernel.h/.cpp           总控：scan → validate → enable → start → stop，唯一对外门面
├── Manifest.h/.cpp         清单数据结构（内存模型 v2）+ 解析
├── ManifestValidator.cpp   字段校验、兼容映射、路径穿越防护
├── EventBus.h/.cpp         主题 → 订阅者列表，同步派发，异常隔离
├── Registry.h/.cpp         能力表：capability → provider 列表
├── SlotRegistry.h/.cpp     UI 槽位表：slot → 贡献列表
├── Pipeline.h/.cpp         出站/入站中间件链（有序、可短路、可改写）
├── PluginState.h           实例状态枚举 + 状态名翻译
├── ProcessHost.h/.cpp      单个进程型插件：QProcess、stdio、重启策略
├── RpcChannel.h/.cpp       NDJSON 分帧 + JSON-RPC 2.0 请求配对/超时
├── RpcDispatcher.h/.cpp    主程序侧方法实现（host.* / chat.* / ui.*）
├── PermissionSet.h/.cpp    权限声明、校验、授权记录
├── PluginLog.h/.cpp        每插件环形日志缓冲（供面板显示）
└── KernelSettings.h/.cpp   QSettings 读写（启用/信任/授权）

client/src/ui/
├── PanelRendererRegistry.h/.cpp   panel.type → QWidget 工厂
├── PluginLogView.h/.cpp           日志页（M1 交付）
└── PluginManagerPanel.cpp         改造为「注册进渲染表的内置渲染器」
```

**构建约束（务必遵守）**：`scripts/build-client.ps1` 会递归扫 `src/` 下所有 `.cpp`，并用**文件 basename** 作为 `.o` 名。因此新增文件名必须全项目唯一（现有基名清单让脚本自己查，不要在本文件里抄数字——数字一定会过期）。

---

## 6. 清单 v2（apiVersion = 1）

### 6.1 完整示例

```json
{
  "apiVersion": 1,
  "id": "hub",
  "name": "TYChat 服务端",
  "version": "0.2.0",
  "description": "内置 Hub，让本机成为聊天服务器",
  "author": "neolxsky",

  "runtime": {
    "type": "process",
    "entry": "TYChat-backend.exe",
    "args": ["--host-bridge"],
    "readyTimeoutMs": 5000,
    "restart": { "policy": "backoff", "maxAttempts": 3, "windowMs": 60000 }
  },

  "requires": { "hostApi": 1, "plugins": [] },

  "permissions": ["FsReadPlugin", "FsWriteAppdata", "NetListen:8418"],

  "contributes": {
    "capabilities": ["service.hub"],
    "menus": [
      { "id": "hub.start", "slot": "MenuServices", "label": "启动服务端", "action": "plugin.start" }
    ],
    "panels": [
      { "id": "hub.panel", "slot": "TabsRight", "title": "服务端", "renderer": "html", "file": "panel.html" }
    ],
    "pipelines": [{ "stage": "Inbound", "priority": 100 }]
  },

  "subscriptions": ["ChatMessageInbound", "ConnState"]
}
```

### 6.2 字段规则

| 字段 | 必需 | 规则 |
|---|---|---|
| `apiVersion` | 否 | 整数。**缺失 = 1**，并标记 `legacy = true`（只登记不授 API）。大于 `XPR_API` 直接拒绝并提示升级客户端 |
| `id` | 是 | `[A-Za-z0-9_-]{1,64}`，全局唯一；重复时后扫描者拒绝 |
| `name` | 是 | ≤ 64 字符 |
| `version` | 是 | 语义化版本，仅展示与排序，不做强校验 |
| `runtime.type` | 是 | `process`（独立进程）/ `in-process`（内置，无进程）。**旧 `type: "builtin"` 映射为 `in-process`** |
| `runtime.entry` | process 必需 | 必须在插件目录内，`canonicalFilePath` 前缀校验（沿用现有实现） |
| `runtime.readyTimeoutMs` | 否 | 默认 5000；RPC 模式超时未握手 → `Failed`（握手超时，不重启）；inherit 模式超时 → 标记 `legacy` |
| `requires.hostApi` | 否 | 默认 1。整数上限比较 |
| `requires.plugins` | 否 | 依赖的插件 id 列表；用于环检测（`removeDependencyCycles`）并在启动时强制：`Kernel::start` 要求每个依赖都已安装、有效且处于 `Ready`，否则拒绝启动并提示原因；依赖插件停止/崩溃/失败时级联停止依赖它的插件 |
| `permissions` | 否 | 见第 11 节；未知权限名 → 忽略并记警告 |
| `contributes.*` | 否 | 见第 10 节 |
| `subscriptions` | 否 | 事件主题数组，未知名忽略 |

### 6.3 旧清单兼容映射（必须实现，保证存量安装不炸）

| 旧字段 | 映射到 |
|---|---|
| `type: "server"` | `capabilities: ["ServiceServer"]` |
| `type: "tool"` | `capabilities: ["tool"]`（v1 起**真的可加载**） |
| `type: "builtin"` | `runtime.type = "in-process"` |
| `entry` | `runtime.entry` |
| `ui.menu[]` | `contributes.menus[]`（`slot="MenuServices"`，`action` 缺省 `plugin.start`） |
| `ui.panel` | `contributes.panels[0]`，`renderer` = `panel.type`（`html` / `plugin-manager` → `builtin.manager`） |

映射在 `ManifestValidator` 内完成，内存模型只有 v2 一种形态——**不保留两套结构体**。

---

## 7. 生命周期状态机

```
          ┌─────────── Disabled（用户禁用 / _disabled_ 前缀）
          │
Discovered ─► Validated ─► Armed ─► Starting ─► Handshaking ─► Ready
     │                         │                      │            │
     │ 校验失败                 └─ in-process ─────────┘            │
     ▼                                                             ▼
  Rejected                                                   Stopping ─► Stopped
                                                                 │
              Crashed ◄──── 进程异常退出 ────────────────────────┘
                 │
                 ├─ restart.policy=backoff 且未超窗口配额 → 回 Starting
                 └─ 超配额 → Failed（熔断，面板标红，禁止自动重启）
```

**关键规则**

- 状态迁移只发生在 `Kernel` 内，`ProcessHost` 只上报事实。
- `Handshaking` 阶段由**插件主动**发 `PluginHello`；内核回 `HostWelcome`（含 `apiVersion`、授予的权限、可见槽位）。
- 超时未握手：`Ready(legacy)` —— 保留旧能力（launch/stop/日志），不授予任何 `host.*` 方法。**这条是旧 hub 插件零改动可用的前提。**
- 退出序：`HostShutdown` → 等 3s → `terminate()` → 等 2s → `kill()`。日志写 `[xpr] force-kill <id>`。

---

## 8. RPC 契约（NDJSON / JSON-RPC 2.0）

**通道**：插件进程 `stdin`（入）、`stdout`（出），一行一个 JSON 对象。
**规则**：
- `stdout` **只允许** NDJSON 协议帧；人类可读日志必须走 `stderr`。
- 非 JSON 的行 → 当普通日志收（兼容不听话的旧插件），不报错。
- 单行上限 1 MiB，超限断开并标 `Failed`。
- 请求超时默认 10s，超时回 `-32001 timeout` 并记日志。

### 8.1 插件侧发起（plugin → host）

| method | 权限 | 说明 |
|---|---|---|
| `PluginHello` | — | `{apiVersion, pluginVersion}`；内核回 `HostWelcome`，此为握手唯一入口 |
| `HostLog` | — | `{level, message}` |
| `HostNotify` | `Notify` | `{title, body}` 桌面通知 |
| `chat.send` | `chat.send` | `{conversationId, text}`，返回 `{seq, id}` |
| `ChatHistory` | `ChatRead` | `{conversationId, before?, limit?}` |
| `ConvList` | `ChatRead` | 返回会话数组（结构与协议 6 节一致） |
| `UiStatusbarSet` | — | `{text, ttlMs?}` |
| `UiPanelUpdate` | — | `{panelId, html\|kv}` 让主程序重绘自己的面板 |
| `HostConfigGet/set` | — | 插件私有配置（存 `QSettings` 的 `plugins/<id>/` 组） |
| `HostStorageGet/set` | `FsWriteAppdata` | 插件私有 KV 存储（JSON 文件） |
| `HostStop` | — | 请求内核停止自己 |

### 8.2 内核侧发起（host → plugin）

| method | 说明 |
|---|---|
| `HostWelcome` | 握手回执：`{apiVersion, permissions[], slots[], capabilities[]}` |
| `HostEvent` | `{topic, payload, ts}`，单向通知 |
| `HostPipelineInvoke` | `{stage, message}` → 回 `{action: "pass"\|"drop"\|"replace", message?}` |
| `HostPing` | 健康检查，2s 无响应记一次失联 |
| `HostShutdown` | 优雅退出请求 |

### 8.3 错误码

| code | 含义 |
|---|---|
| `-32600` | 非法请求 |
| `-32601` | 方法不存在或不支持 |
| `-32602` | 参数错误 |
| `-32001` | 超时 |
| `-32003` | 权限不足（附带所需权限名） |
| `-32004` | 状态不允许（例如未 Ready 就调 `chat.send`） |

---

## 9. 事件主题（v1 全集，13 个）

命名 `domain.object.verb`，**payload 一律复用协议 body 结构**，不新造模型。

| topic | 时机 | payload |
|---|---|---|
| `AppReady` | 主窗口就绪 | `{}` |
| `ConnState` | 连接状态变化 | `{state}` |
| `AuthOk` | 登录成功 | `{user}` |
| `ConvCreated` | 新会话 | 会话对象 |
| `ConvUpdated` | 未读/最后消息变化 | 会话对象 |
| `ConvOpened` | 用户切到某会话 | `{conversationId}` |
| `PresenceChanged` | 在线名单变化 | `{users[]}` |
| `ChatMessageInbound` | 收到消息（落库后、渲染前） | 消息对象 |
| `ChatMessageOutbound` | 用户发出（编码前） | 消息对象 |
| `ChatMessageAcked` | 服务端 ack | `{id, seq}` |
| `ThemeChanged` | 深浅色切换 | `{mode}` |
| `PluginError` | 任意插件故障 | `{pluginId, code, message}` |

**派发规则**：同步派发、按订阅表过滤、单订阅者异常不得打断其他订阅者（`try/catch` 隔离 + 记 `PluginError`）。订阅者在 `Ready` 之后才收到事件；`Stopping` 后立即取消订阅。

---

## 10. 槽位与渲染器

### 10.1 槽位（v1 仅 6 个，宁少勿多）

| slot | 位置 | 允许的贡献 |
|---|---|---|
| `MenuServices` | 顶部菜单「服务」 | 菜单项 |
| `MenuTray` | 托盘右键菜单 | 菜单项 |
| `TabsRight` | 右侧标签页 | 面板 |
| `StatusbarLeft/right` | 底部状态栏 | 纯文本 |
| `ChatComposerToolbar` | 输入框工具条 | 按钮（触发 RPC） |

钉死 6 个的理由：槽位一旦发布就不能改名（插件会挂），所以只开真正被需求验证过的。新增槽位不算破坏性变更，删除/改名算。

### 10.2 渲染器

| renderer | 实现 | 说明 |
|---|---|---|
| `html` | `QTextBrowser` | 现状，无 JS |
| `kv` | 主程序表格 | 插件只交键值数组，**最安全**，适合日志/状态类面板 |
| `builtin.manager` | 内置面板 | 由内核注册，等价于现在的 `plugin-manager` |
| `log` | 内置日志视图 | 显示某插件 stdout/stderr 环形缓冲 |

**v1 明确不引入 JS 引擎。** 交互靠 `UiPanelUpdate` 让主程序重绘——插件要刷新面板，发 RPC 拿数据再回推 HTML；不做 WebView，避免 `QtWebEngine` 让安装包从 14 MB 涨到 120 MB。

---

## 11. 权限

| 权限 | 含义 |
|---|---|
| `FsReadPlugin` | 读自身目录（默认授予） |
| `FsReadAppdata` / `FsWriteAppdata` | 读写 `%APPDATA%/TYChat/plugins/<id>/` |
| `NetListen:<port>` | 监听端口（`*` 表示任意） |
| `NetConnect` | 主动外连 |
| `ChatRead` | 读会话与历史 |
| `chat.send` | 以用户身份发消息 |
| `Notify` | 桌面通知 |
| `ProcessSpawn` | 启动子进程 |
| `Clipboard` | 读写剪贴板 |

**执行策略（已实施，与初版方案的差异见下）**

判定链是 **fail-closed** 的三步：

1. 内核必须已注入 `TrustStore`（未注入 → 一律拒绝）
2. 用户确认过的内容指纹 == 当前内容指纹（即「已信任」；指纹覆盖插件目录内除隐藏文件与根 `settings/` 外的全部文件，含代码/脚本）
3. 用户授予的权限列表包含该权限

**清单只负责声明，不负责授予。** 插件在 `plugin.json` 里写 `"permissions": ["ChatSendAsUser"]`
只是"申请"，必须经过用户确认才会进入授权列表；清单、代码/脚本或任一被指纹覆盖的文件
改一个字节，指纹就不匹配，授权立即失效。

> **与初版方案的差异**（评审后修正）：
> - 初版计划让插件通过 `permissionsMode: advisory|strict` 自选宽松模式 —— **已删除**。
>   插件能把自己设成 advisory 就等于安全机制形同虚设。现在由内核统一强制。
> - 初版说「M1–M3 只记录不拦截」作为过渡 —— 实际直接落地了强制模式，
>   因为 TrustStore 与确认框同期完成，没有过渡期需求。
>
> **已补做（2026-12-18）**：确认框改为逐项复选框（`ChatSendAsUser` 默认不勾选）；
> 插件内容变化（`changed()`）时默认全部不勾选（不悄悄扩大授权）；「授权管理…」复用确认框（按钮「保存授权」）。

---

## 12. 持久化

沿用 `QApplication::setOrganizationName("TYChat")` + `setApplicationName("TYChat")`，即 `%APPDATA%/TYChat/TYChat.ini`，新增组：

```ini
[plugins]
enabled/<id>=true
trusted/<id>=sha256:...
apiVersionGranted/<id>=1

[plugins/log]
maxLinesPerPlugin=2000
```

内置字段 `plugins/enabled/<id> = false` 时插件进入 `Disabled` 状态，但**保留目录不动**（与现有 `_disabled_` 前缀机制并存；前缀仍是文件级兜底）。

---

## 13. 分阶段实施

每阶段独立可编译、可测试、可上线；上阶段不绿不许进下阶段。

### M0 · 骨架（不改行为）

> 状态：**已完成（2026-12-14）**。`client/src/xpr/` 已落地，`core/PluginManager` 已降级为门面，
> 测试 **114 项全绿**（含两份真实插件清单样本）。
>
> 交付内容：
> - `PluginState`（含 `Legacy` / `NeedsRestart` / `Removed`）/ `Manifest`（v2 内存模型 + `manifestHash` + `stdio`）/ `Manifest.cpp`（纯解析）
> - `ManifestValidator`（校验 + v1→v2 兼容映射 + 路径穿越防护）
> - `Kernel`（**增量对账**扫描、id 去重、依赖环检测、拒绝记录、启动、静态工具）
> - `shared/plugin-api.h`（契约常量唯一出处：版本、路径变量、事件、槽位、权限）
> - `PluginManager` 兼容门面（公开签名不变，按 `Manifest` 逐字段投影）
> - 测试从 11 组扩到 25 组：apiVersion 缺省=1、超版本拒绝、类型映射、重复 id、v2 清单、
>   内置渲染器映射、面板越界、**同级前缀穿越**、stdio 默认 inherit、**对账保留状态**、
>   目录消失、**依赖环**、路径变量展开、真实样本冒烟
>
> 已吸收评审：P0-1（字段）、P0-2（bug 修复）、P0-3（reconcile 骨架）、P1-1（枚举）、
> P1-5（环检测）、P2-1（变量表同源）、P2-3（过期事实）、P2-5（只读边界）。

- 新建 `xpr/` 全部头文件 + `Manifest`/`Kernel`/`ManifestValidator` 实现。
- `core/PluginManager` 降级为兼容门面：内部委托 `Kernel`，公开签名不变（`scan/plugins/count/hasType/findFirst/launch/expandPath/pluginDirOf`）。
- 现有 11 项 `test_plugin` 断言全部保持通过（`PluginInfo` 保留为视图结构，由 `Manifest` 投影而来）。
- 顺手清理 `expandPath` 里的死代码（`vars` 数组 + `Q_UNUSED`，现 `PluginManager.cpp:182-189`）。

**验收**：`tychat-tests.exe` 全绿；`tychat.exe` 行为与重构前逐像素一致。

### M0.25 · 契约冻结

> 状态：**已完成（2026-12-14）**。
>
> - `docs/plugin-api.md` 冻结四张表：16 个 RPC 方法、13 个事件、6 个槽位、10 个权限 + 7 个错误码。
> - 常量集中到 `shared/plugin-api.h`（版本、方法名、事件名、槽位名、权限名、错误码、路径变量），文档与代码同源。
> - 冻结规则写死：v1 内只允许**新增**；改名/删除/改语义必须递增 `XPR_API_VERSION`。

### M0.5 · 受管进程 + 日志

> 状态：**已完成（2026-12-14）**，按评审建议合并为 **M0.5**。
>
> 交付内容：
> - `ProcessHost`：`QProcess` 受管，捕获输出、状态机、`HostShutdown` → terminate → kill 的停止序、崩溃后 1s/2s/3s 退避重启、60s 窗口内 3 次后熔断为 `Failed`。
> - `PluginLog`：每插件 2000 行环形缓冲，`stderr` 与非协议 `stdout` 全部入册。
> - `RpcChannel`：NDJSON 分帧（跨 chunk、CRLF、1 MiB 上限）、JSON-RPC 2.0 配对、请求超时。
> - `Kernel` 接入运行态：`start/stop/restart/isRunning/stateOf/pidOf/logOf`，`pluginStateChanged` / `pluginLogAppended` 信号；`scan()` 对账时保留运行实例，目录消失先停进程。
> - 门面扩展：`stop/restart/isRunning/stateOf/pidOf/logOf/findById`；`launch()` 语义改为「已提交启动请求」。
> - UI：插件面板新增启动/停止/重启、状态列实时刷新、日志面板；状态栏文案改由 `pluginStateChanged` 驱动（评审 P1-8）。
>
> **stdio 的实际决策（与评审建议的差异）**：M0.5 起所有插件统一受管，`inherit` 模式用 `MergedChannels` 捕获输出并**在启动后立即关闭 stdin**。原因是 GUI 进程没有控制台，交互式插件（Hub 启动器）读 stdin 会永远阻塞；关闭 stdin 给 EOF 后它走默认值继续跑，同时输出可进日志。`rpc` 模式则分离通道并等待 `PluginHello`。
>
> **已知环境限制**：在受限沙箱（作业对象禁止创建管道）里 `QProcess` 会报
> `pipe: 操作已成功完成`（errno=0 的假错误），此时进程用例自动跳过。测试程序会打印诊断
> `QProcess(管道)=fail, startDetached=ok`。真实桌面环境不受影响；如需验证请直接运行
> `build/client/bin/tychat-tests.exe` 查看 `[rpc]` 段是否出现跳过提示。

- `ProcessHost` 替换 `startDetached`：受管子进程、捕获 stdout/stderr、退出码回收。
- `PluginLog` 环形缓冲；`PluginLogView` 新增「运行中插件 / 日志」页。
- 插件管理面板增加「停止 / 重启 / 查看日志」，状态列显示 `Ready/Stopped/Crashed(exit=N)`。
- 修正 `PluginManagerPanel::updateButtons` 用目录名 `endsWith("ExPluginManager")` 判断内置的脆弱写法（现 `PluginManagerPanel.cpp:256`），改为读 `runtime.type`。

**验收**：Hub 插件被主程序启动后，能在面板看到它真实的启动输出；点「停止」进程真的退出；手工 kill 后状态变 `Crashed`。

### M1.5 · 异步扫描

> 状态：**已完成（2026-12-14）**。
>
> 扫描与校验是纯 IO + 解析，原先同步跑在 UI 线程——面板每次刷新、每次启停后都要重扫，插件一多就会卡顿。
>
> - `Kernel::scanAsync()` 立即返回：目录列举在主线程（很快），**每个插件目录一个 `DirScanTask`** 丢进专用 `QThreadPool`（线程数 = min(核数, 4)）。
> - 任务只做纯 IO/解析，不碰 Kernel 成员；结果经队列连接回主线程，由 `onDirScanned` 按 index 回填，保证合并顺序与目录排序一致。
> - **generation 校验**：连续刷新时只有最后一批结果被采纳，过期任务直接丢弃。
> - 合并逻辑（对账、去重、状态写回、依赖环检测）与同步 `scan()` **完全共用** `applyResults()`，不存在两套语义。
> - `PluginManager::scanAsync()` + `scanStarted` / `scanFinished`；面板改为「正在扫描插件…」→ 完成信号后再重建表格。
> - 析构时 `pool->clear()` + `waitForDone()`，避免回调打到已销毁对象。
>
> **实测（40 个合成插件）**：同步 29 ms / 异步 18 ms。
> 结论：并行确有收益但量级很小（小文件 IO 在 SSD 上本来就快）；**异步的真正价值是不阻塞 UI**——
> 插件数量增长、或插件目录位于机械盘/网络盘时，这个差距才真正拉开。

### M2 · 事件总线 + RPC

> 状态：**已完成（2026-12-14）**。
>
> - `EventBus`：13 个主题，订阅式过滤（未订阅不发送），**非阻塞入队 + 下一轮事件循环派发**，队列上限 512 丢最旧，插件停止/崩溃/目录移除时自动退订。
> - `RpcDispatcher`：实现 `plugin-api.md` 1.1 节的 12 个方法（`HostLog` / `HostNotify` / `ConvList` / `ChatHistory` / `ChatSendAsUser` / `UiStatusbarSet` / `UiPanelUpdate` / `host.config.*` / `host.storage.*` / `HostStop`），未实现方法回 `-32601`。（2026-12-21 注：后来已扩展到 `HostCommandInvoke` / `HostMessageAction` / `HostCapability*` / `HostCardAction` 等；清单以 protocol 为准。）
> - 握手后自动订阅清单里的 `subscriptions`，并下发 `HostWelcome`（含 apiVersion / 权限 / 能力 / 槽位）。
> - `HostCallbacks` 注入：内核通过一组 `std::function` 调用主程序能力，**内核源码里不出现任何业务名词**。
> - `MainWindow` 接入 5 个事件源：`AuthOk` / `ConnState` / `ConvCreated` / `ConvUpdated` / `PresenceChanged` / `ChatMessageInbound|Outbound`；payload 走白名单投影（`messageToEvent` / `conversationToEvent`），协议字段变化不会直接漏给插件。
> - 示例插件 `examples/ExPlugin/PingPong/`：订阅 `ChatMessageInbound`，收到 `!ping` 用 `ChatSendAsUser` 回 `pong`。
>
> **权限**：M2 只记录不拦截（`permissionNoted` 信号 + 日志），M4 才强制。
> **`UiPanelUpdate`**：M2 只暂存数据并发出 `panelUpdated`，真正的渲染在 M3。
>
> 测试：`[m2] 22 项`（订阅过滤、退订、异步性、5 个 RPC 方法与 4 类错误码）。

- `RpcChannel`（NDJSON 分帧、id 配对、超时）、`RpcDispatcher`（8.1 全部方法）、`EventBus`（9 节 13 主题）。
- 示例插件 `PingPong`：订阅 `ChatMessageInbound`，内容为 `!ping` 时 `chat.send("pong")`。
- 日志面板用新 RPC 通道验证往返。

**验收**：不改主程序一行代码，往 `ExPlugin/` 丢入 `PingPong` 即可用；旧 hub 插件仍正常启动（走 legacy 路径）。

### M6 · JavaScript SDK（Node 模块）

> 状态：**已完成（2026-12-14）**。
>
> 目的：让插件可以用 JS 写，同时**彻底绕开 ABI 脆弱问题**——JS 插件跑在独立进程里，
> 只依赖文本协议与本 SDK，不依赖编译器与 Qt 版本。
>
> - `sdk/node/xpr.cjs`：零依赖单文件，封装 `PluginHello` 握手、事件分发、12 个 RPC 方法、
>   请求 id 管理、超时、`HostPing` 自动回包、`HostShutdown` 默认退出。
> - 输入/输出流可注入（`options.input/output`），因此自测可以完全不依赖主程序：
>   `sdk/node/selftest.cjs` 用内存流跑完整闭环（21 项断言）。
> - `examples/ExPlugin/PingPong/` 保留裸协议写法作为对照；SDK 用法见 `sdk/node/README.md`。
> - C++ 侧新增端到端测试 `testSdkPluginEndToEnd`：内核驱动一个用 SDK 写的临时插件，
>   验证 握手 → 事件 → `chat.send` 全链路。
>
> 插件作者视角：
>
> ```js
> const { connect } = require('./xpr.cjs');
> const host = connect();
> host.on('ChatMessageInbound', (p) => {
>   if (p.message.text === '!ping') host.chat.send(p.message.conversationId, 'pong');
> });
> ```
>
> **注意**：插件脚本必须是 `.cjs`。项目根 `package.json` 有 `"type": "module"`，
> `.js` 会被当 ESM，`require` 不可用。

### M3 · 槽位与渲染器

> 状态：**已完成（2026-12-14）**。
>
> - `ui/PanelRendererRegistry`：`panel.type → 工厂函数 → QWidget` 查表。
> - 删除了 `MainWindow::setupPluginPanels` 里的 `if (panel.type == "plugin-manager")` 硬编码分支；
>   面板管理自身也变成注册表里的一项 `builtin.manager`（自举）。
> - 未注册的渲染器不再被静默跳过，而是在标签页显示「未知渲染器：xxx / 插件：yyy」——
>   这正是自举可验证的证据：注释掉注册，面板立刻变成占位提示。
> - 三种渲染器：`html`（QTextBrowser，无 JS）、`kv`（主程序表格，最安全）、`builtin.manager`（内置面板）。
> - `KvPanelWidget`：插件交 `{label,value,level}` 行，主程序渲染成表格；`level` 决定颜色。
> - `UiPanelUpdate` 真正生效：内核按 `pluginId/panelId` 存下 payload，kv 面板订阅
>   `pluginPanelUpdated` 实时刷新，打开面板时从**内核缓存**读初始数据。
> - ~~未做~~ **已实现（2026-12-21）**：`HostPanelPull`（右侧面板首次可见时内核发请求，插件回 `{}` 后用 `UiPanelUpdate` 推数据，见 protocol §1.2/§1.4）。
> - `PluginPanel` 增加 `id` 字段，渲染器工厂拿到完整 `PluginInfo` 上下文。
>
> 测试：`[m3] 12 项`（未注册返回空、工厂派发、空工厂被拒、kv 行渲染与清空）。

- `PanelRendererRegistry`：删除 `MainWindow.cpp:430` 的 `if (panel.type == "plugin-manager")`，改为查表。
- `PluginManagerPanel` 自举：以 `panelId = "ExPluginManager.panel"`, `renderer = "builtin.manager"` 注册。
- 槽位 `MenuServices` 打通：菜单项由贡献生成，含 `plugin.start` / `plugin.stop` 内置动作。

**验收**：注释掉内置渲染器注册后，面板列出现在显示「未知渲染器 builtin.manager」——证明内核不再认识它。

### M4 · 消息管道 + 权限强制

> 状态：**已完成（2026-12-14）**，范围按实际情况收敛，见下方「未做」。
>
> **管道**（`xpr/Pipeline`）
> - 按 `contributes.pipelines[].priority` 排序（小优先级先跑，同优先级按 id 稳定排序）。
> - 支持 `pass` / `drop` / `replace`：任一插件 drop 立即终止，replace 替换后继续问下一个。
> - **预算内超时一律按 pass 放行**；超时后到达的回包被忽略。并发请求进入上限 4 的 FIFO 队列，满则回 `busy=true`（明确拒绝）。
> - 单插件请求上限 80 ms、整条管道 120 ms——跨进程同步往返做不到评审写的 16 ms，
>   这里的取舍是「宁可放过一条消息，也不卡住发送」。
> - 接入点：`MainWindow::sendCurrent()` 的 **Outbound** 段。插件在管道里卡死 / 崩溃 / 超时，
>   消息照常发出。
>
> **权限**
> - 清单新增 `permissionsMode`：`advisory`（默认，只记录不拦截）/ `strict`（未声明即返回 `-32003`）。
> - 五个方法真正受控：`HostNotify` / `ConvList` / `ChatHistory` / `ChatSendAsUser` / `host.storage.*`。
> - 默认仍为 advisory，存量插件行为不变（评审 P1-2 的过渡策略）。
>
> **未做**（2026-12-21 注：以下两项均已实现——Inbound 管道已接入；首次启用确认框 + 目录内容指纹信任已做（M4.5））
> - **Inbound 管道**：需要在 `SessionStore` 落库前拦截，涉及模型层改动，留 M4.5。
> - **首次启用确认框 + 内容指纹信任记录**：需要 UI 交互，面板仍由另一条线在改，留 M4.5。
>
> 测试：`[m4] 20 项`（管道 pass/drop/replace/超时/并发拒绝、权限 advisory/strict/已授权），
> 另有 `[rpc]` 里的端到端 `HostPipelineInvoke` 往返（真实 Node 插件返回 replace）。

- `Pipeline`：`Inbound` / `Outbound` 两段，按 `priority` 排序，支持 `pass/drop/replace`。
- 接入点：`MainWindow::onMessageAppended` 之前、`sendCurrent` 之后。
- 打开权限拦截（`-32003`）、首次启用确认框、内容指纹信任记录。

**验收**：`tone` 示例插件把出站消息结尾自动加 `~`，且关闭插件后立刻失效；未授权插件调 `chat.send` 被拒。

### M4.5 · 信任确认

> 状态：**已完成（2026-12-14）**。补齐 M4 里没做的「首次启用确认框 + 内容指纹信任记录」。
>
> - `xpr/TrustStore`：信任存储接口 + `SettingsTrustStore`（QSettings 的 `plugins/trusted/<id>`）
>   + `MemoryTrustStore`（测试用）。抽接口是为了让信任判断能脱离注册表单测。
> - **信任的对象是插件目录内容而不是插件名**：记下用户确认时的 `manifestHash`（目录内容指纹：除隐藏文件与根 `settings/` 外全部文件的相对路径 + 内容，含代码/脚本），
>   任一文件改一个字节（升级、改权限、被篡改）就对不上，需要重新确认。
> - `Kernel::trustInfo()` 返回 `{storedHash, currentHash}`，派生 `trusted()` / `needsConfirm()` / `changed()`。
> - UI：首次启用或清单变更时弹确认框，逐条列出权限的**人话说明**（`ChatSendAsUser` →
>   「以你的身份发送消息」），并显示内容指纹前 16 位供人工核对。
> - 接入两个启动入口：插件面板的「启动」、菜单里的 `launch` 动作。
> - 用户取消 → 不启动，面板提示「已取消启动：插件未被信任」。
>
> 测试：`[m4.5] 35 项`（信任三态、内存/QSettings 双存储、清单变更检测、确认框文案、权限翻译）。

### M5 · 文档与发布

- `docs/plugin.md` 升级为 v2（保留 v1 章节 + 「从 v1 迁移」表），新增 `docs/plugin-api.md`（RPC 方法表 + 事件表 + 权限表 + 示例插件骨架）。
- `shared/plugin-api.h` 常量头（`XPR_API = 1`）供 C++ 侧与文档共同引用。
- Hub 插件清单补 `apiVersion: 1`，`TYChat-Hub-Setup` 同步。

**验收**：新写一个插件只需要看两份文档，不需要读内核源码。

---

## 14. 测试计划

| 类别 | 用例 |
|---|---|
| 清单（迁移现有 11 项） | 空目录、合法插件、缺字段、entry 缺失、路径穿越、坏 JSON、多插件、无 ExPlugin 目录、UI 注入、面板文件缺失、变量展开 |
| 清单（新增） | `apiVersion=0/2` 拒绝；缺失=1 且 `legacy`；`type` 旧字段映射正确；`id` 重复时后者被拒；`requires.plugins` 环检测 + 启动前置依赖强制 + 停用级联 |
| RPC | NDJSON 跨 chunk 分帧；单行 >1 MiB 断开；id 乱序回包配对；超时 `-32001`；未 Ready 调用 `-32004`；非法方法 `-32601` |
| 进程 | 启动成功/失败；退出码回收；`Crashed` → backoff 重启；窗口内超配额 → `Failed` 熔断；强制退出序 |
| 事件 | 订阅过滤（未订阅收不到）；单订阅者抛异常不影响其他；`Stopping` 后退订 |
| 槽位 | 重复注册同一 slot 的排序；插件禁用后贡献撤销干净 |
| 权限 | 未授权 → `-32003`；哈希变化触发重新确认；`FsWriteAppdata` 越界写入被拒 |

**测试基建**：`xpr` 层全部只依赖 `Qt6Core`，`QCoreApplication` 即可测（不需要 offscreen）；进程类测试用 `client/tools/` 里新增的小假插件 exe，或用 `node -e` 临时脚本。

---

## 15. 风险与红线

| 风险 | 处置 |
|---|---|
| 目录名 `ExPlugin` 被顺手改掉 | **禁止**。NSIS、Hub 安装器、存量安装三处硬依赖 |
| 中文路径导致 moc/编译失败 | 新文件只用 ASCII 相对路径，`-Isrc` 已覆盖；不要写绝对路径 include |
| obj basename 冲突 | 新增文件名全项目唯一（本方案已核对 28 个现有基名） |
| 重启风暴 | 60s 内最多 3 次，超限熔断 |
| stdout 混入非协议输出 | 非 JSON 行降级为日志；文档强制「日志走 stderr」 |
| 内核越写越胖 | 每个 PR 复查：内核目录内不得出现业务名词；`Kernel.cpp` 超 600 行即视为信号 |
| 为对称而拆 UI | 4.3 节红线：widget 不外移 |

---

## 16. 附：与 DSH「Everything is a Plugin」的对照

| DSH 成立的条件 | TYChat 的对应手段 |
|---|---|
| 插件同进程、同语言、零 IPC 成本 | **做不到**（MinGW Qt ABI 脆弱）→ 承认双运行时：`in-process` 仅给官方插件，其余走进程 + RPC |
| 内核暴露宽而稳的 API | XPR 8.1 方法表 + 13 个事件主题，且 payload 复用协议结构，避免二次维护 |
| 清单声明依赖与版本 | `requires.hostApi` / `requires.plugins` |
| 插件贡献 UI 有统一抽象 | 6 个钉死槽位 + 4 种渲染器 |
| 插件可禁用、可隔离崩溃 | 状态机 + 熔断 + 权限最小化 |

> 「Everything is a Plugin」在 C++ 桌面端的正确形态不是「所有代码都进插件」，而是「**所有决策点都进插件**」。骨架留在内核，判断力交给插件。

---

## 17. 评审意见吸收状态

来源：`docs/plugin-kernel-review.md`（对照现有代码逐条审阅）。处置如下，**M0 已落地的标 ✅**。

### 阻塞级（M1 之前必须解决）

| 项 | 处置 | 阶段 |
|---|---|---|
| P0-1 Hub 插件被 stdio 桥接挂死 | ✅ **已解决**：`runtime.stdio` 默认 `inherit`——受管 + 合并捕获 + 启动即关闭 stdin（交互式启动器拿到 EOF 而非永久阻塞）；`rpc` 才桥接 NDJSON，5 s 未握手直接终止 | M0.5 |
| P0-2 `resolveInside` 前缀穿越 | ✅ 已修：改为「目录 + 分隔符」比较并为目录本身单独判定；表 `../hub2/x.exe` 用例已自动化 | M0 |
| P0-3 `scan()` 清空运行实例 | ✅ **已改 reconcile**：按 id 对账，清单未变保留状态，变化标 `NeedsRestart`，目录消失先停进程再摘除 | M0.5 |
| P0-4 同步事件冻结 UI | 采纳：**事件异步投递（<1 ms 入队）、管道同步但 16 ms 硬超时后按 `pass` 放行**。契约里写死一句：「任何在内核主线程上等待插件回包的代码路径都是 bug」 | M2 |

### 设计修正

| 项 | 处置 | 阶段 |
|---|---|---|
| P1-1 `Ready(legacy)` 语义混叠 | ✅ 枚举含 `Legacy` / `NeedsRestart` / `Removed`，迁移逻辑已接入；legacy 插件超时后进 `Legacy` 而非假 Ready | M0.5 |
| P1-2 权限从记录切拦截是破坏性变更 | 采纳：M4 先跑一个版本的**影子模式**（只记「本会被拒」），再开真拦截；清单加 `permissionsMode: strict/advisory` | M4 |
| P1-3 `chat.send` 可冒充用户 | **部分采纳（待定，见下方「需要拍板」）**：权限名改为 `ChatSendAsUser` 并默认不授予；消息体强制带 `via: <pluginId>` 角标。是否 v1 直接只读留待主人决定 | M2 |
| P1-4 payload 直接复用协议 body | 采纳：复用只是实现手段。契约冻结一份「插件可见字段子集」，派发前做白名单投影 | M2 |
| P1-5 `requires.plugins` 无环检测 | ✅ 已实现：扫描后 DFS 三色标记检环，环上插件 `Rejected("循环依赖：A → B")`，其余插件不受影响 | M0 |
| P1-6 工具条按钮没有 host→plugin 方法 | 采纳：补 `HostUiAction`，`actionId` 必须在 `contributes.menus[].id` 登记过才渲染 | M3 |
| P1-7 `kv` 渲染器无 schema | 采纳：写死 `{panelId, kind:"kv", rows:[{label,value,level}]}`；首次可见才 `HostPanelPull`，禁止 Ready 阶段主动推 | M3 |
| P1-8 M1 换进程模型后 UI 文案会骗人 | ✅ 已改：`pluginStateChanged(id,state,detail)` 驱动状态栏；`launch()` 注释与调用点都改为「已提交启动请求」 | M0.5 |

### 细节

| 项 | 处置 | 阶段 |
|---|---|---|
| P2-1 `expandPath` 变量表不全 | ✅ 变量表挪进 `shared/plugin-api.h`（并补齐 `%PROGRAMDATA%`/`%SYSTEMROOT%`/`%PUBLIC%`）；`build-client.ps1` 与 `CMakeLists.txt` 增加 `-I../shared`，代码与文档同源 | M0 |
| P2-2 装插件要重启主程序 | 采纳：`QFileSystemWatcher` 监听 `ExPlugin/`，变化即 reconcile（依赖 P0-3），排 M2 不做 M4 | M2 |
| P2-3 两处会过期的事实 | ✅ 已修：删掉「28 个现有基名」的数字、更正「`tool` 至今不加载」的错误表述 | M0 |
| P2-4 缺回滚方式 | **✅ 已实现总开关（2026-12-21）**：`TYCHAT_XPR=0` 时 `PluginManager` 置 `m_disabled`——`scan`/`scanAsync`/`setDevDirs` 直接跳过、不加载任何插件、`plugins()/commands()/messageActions()` 为空、管道无参与者按 pass 放行；`PluginManager::isDisabled()` 可查。旧 v1 直连实现早已删除，因此回退粒度为「禁用全部插件或回退版本」（不再是删代码）。 | 已完成 |
| P2-5 Kernel 职责边界不清 | ✅ 已写入 4.1 节：Kernel 只读文件系统，唯一的写是 QSettings 启用/信任记录 | M0 |
| 合并 M0 + M1 | 不采纳：M0 已独立完成且全绿，合并只会让已付的代价重复付一次；但 M1 范围按评审建议扩大（含日志与状态） | — |
| M0.25 契约冻结 | 采纳，作为 M1 前置：先冻结 `docs/plugin-api.md` 四张表再写 `ProcessHost` | M0.25 |

---

## 18. 需要拍板的两个决定

### 18.1 `chat.send` 在 v1 是否开放

评审建议 v1 只读（`ChatHistory` / `ConvList`），把发消息推到 v2。后果是「收到消息自动回复」这类插件（M2 的 `PingPong` 示例）直接失去意义。

三档可选：

| 档位 | 行为 | 代价 |
|---|---|---|
| A 只读 | 插件完全不能发消息 | 最安全，但示例插件与机器人场景全废 |
| **B 默认不授予 + 角标（推荐）** | 保留 `ChatSendAsUser`，默认不授予；用户点名授权后，消息带 `via: <pluginId>` 角标，Hub 落库记一列 | 需要改协议加 `via` 字段与 Hub 落库列 |
| C 完全开放 | 与用户发消息无差别 | 插件可冒充同事说话，内网场景不可接受 |

### 18.2 是否把 M0 与 M1 合并

**不采纳合并。** M0 已独立完成且全绿，它的价值恰恰是「把行为漂移隔离在一个可回滚的小步里」——现在合并，等于让已经付掉的成本再付一次。M1 的范围已按评审扩大（日志、状态事件、`Legacy` 状态、stdio 桥接），交付价值不受影响。

---

## 开发者模式（P1 §3.4，2026-12-19 补）

- **`tychat.exe --plugin-dev-dir <dir>`**（可多次）：直接加载未打包的插件目录——`<dir>` 本身含 `plugin.json`，或是若干含 `plugin.json` 的子目录的父目录。dev 插件与 ExPlugin 扫描结果按路径去重合并；不复制、不打包。
- **文件监视自动重启**：内核每 1 s 轮询 dev 插件目录的内容指纹（`pluginContentFingerprint`）；指纹变化 → 重扫对账；**正在运行的** dev 插件自动 `restart()`（重新握手）。首次只加载、不自动启动；未运行的插件内容变化只更新清单（`NeedsRestart`）。
- **信任**：dev 插件仍走同一信任模型；代码变化会改变内容指纹 → 需重新确认授权；握手/日志不受影响。
- **RPC 追踪**：`--plugin-trace` 或环境变量 `XPR_TRACE=1` 开启；插件日志写入 `[trace]` 行——`← <method> (id=…)` 入站请求、`→ <Host*> #callId` 出站请求（UiAction / PanelPull / CommandInvoke / CapabilityInvoke / PipelineInvoke）、`✓/✗ callId=…` 完成（插件管理面板的日志区可见）。
- **`sdk/xpr-sim.cjs`**：Node 版宿主模拟器（握手 / HostEvent / HostPipelineInvoke / HostCommandInvoke / HostCapabilityInvoke），`xprpack --watch` 见 sdk README。

## 客户端验签与发布者信任（P1 §3.5，2026-12-20 补）

- `src/core/Ed25519.*`：RFC 8032 Ed25519 验签（5x51-bit limb 实现；SHA-512 用 `QCryptographicHash::Sha512`），
  与 `sdk/xprpack.cjs`、安装器 C# 实现同算法；单测覆盖 RFC 8032 官方向量（空消息、2 字节消息、篡改签名/消息、非法长度）。
- `Core/PluginPackage`（`src/core/PluginPackage.*`）：
  - `readHeader` 解析 reserved 区（272..383）签名：`XSIG` | alg=1(Ed25519) | pad3 | pub32(280) | sig64(312) | pad8；
    签名输入 = 整文件字节但 reserved 112 字节清零；`PluginPackageHeader` 新增
    `signaturePresent / signatureValid / publisherKeyId / publisherPublicKeyHex / signatureError`。
  - `install`：带签名但验签失败的包**拒绝安装**（错误含「签名无效」）；结构校验（payload SHA-256、清单哈希等）照旧先行；
    未签名包仍允许（兼容旧包）。
  - 顺带补齐 `flags` bit1 的 **AES-256-CBC 加密 payload 解密**（Windows CNG `BCrypt`，链接 `-lbcrypt`）：
    `payload = IV(16) || AES-256-CBC(PKCS7(zlib 流))`，key = SHA-256("TYChat/XPRPLUG/v1/7f3a9c2e5b1d4f80")——
    此前客户端只认未加密旧包，xprpack 默认加密的新包装不进客户端；现在 bit1=1 与 bit1=0 都支持。
- `src/core/PublisherTrust.*`：发布者信任记录（QSettings，键 `publisherTrust/<keyId>` = 公钥 hex；
  `isTrusted/trust/untrust/list`）。keyId = SHA-256(公钥) 前 16 hex（小写）。
- 客户端「插件管理」面板（`src/ui/PluginManagerPanel.*`）新增：
  - **「安装插件包…」**：选 `.xprplugin` → `PluginPackage::readHeader` 验签：
    - 签名无效 → 弹「签名无效」拒绝安装；
    - 未签名 → 警告「未签名，无法验证发布者」，可选「仍要安装 / 取消」；
    - 签名有效且发布者未信任 → 弹出「信任此发布者？」（显示 keyId 与公钥 hex），
      按钮「信任此发布者并安装 / 仅本次安装 / 取消」；信任后写入 `PublisherTrust`，同 keyId 后续版本直接通过（每次仍验签）；
    - 已有同 id 插件 → 确认覆盖（备份到 `.backups`）；安装前停止运行中的同 id 插件；安装后刷新列表并 `scanAsync`。
  - **「发布者信任…」**：列出已信任发布者（keyId + 公钥前 16 位），可撤销信任。
- 测试：`tests/test_ed25519.cpp`（41 项，含 RFC 向量、`PluginPackage` 对签名/坏签名/未签名/篡改包的处理、
  `PublisherTrust` 读写）；`sdk/xprpack.cjs` 生成的默认加密签名包作为夹具已实测通过。

## 客户端插件源 / 检查更新 / 更新 / 回滚（P1 §3.5 补完，2026-12-20）

- 新模块 `src/core/PluginSource.*`：
  - 插件源：本地目录（含 `index.json`）、`index.json` 路径，或 `http(s)://` 基地址（末尾可带 `/index.json`）；
    索引格式 `{"plugins":[{"id","version","file"}]}`。HTTP 用 `QNetworkAccessManager` 同步等待（30s 超时，重定向走 NoLessSafeRedirectPolicy）。
  - `fetchIndex / checkUpdates`：按 `index.json` 与本地 `<appDir>/ExPlugin/<id>/plugin.json` 的版本对比，列出可更新/已是最新。
  - `updateFromSource(id, source, ...)`：下载/读取包到 `ExPlugin/.update-tmp` → `PluginPackage::readHeader` 校验 →
    **必须签名有效**（未签名/坏签名拒绝）→ 发布者已受信任（`PublisherTrust::isTrusted`）→ 与 `PublisherTrust::installedPublisher(id)` 记录一致（不一致拒绝「发布者不一致」）→
    `PluginPackage::install(..., overwrite=true)`（覆盖前自动备份旧目录到 `.backups/<id>-<时间戳>`）→ 记录发布者。
  - `rollbackPlugin(id, ...)`：取 `.backups` 下 `<id>-<时间戳>*` 名字序最新的目录；先把当前版本再备份一份（因此重复回滚会在两版间切换），再整体替换插件目录；返回还原后的 `plugin.json` 版本。
  - 已装插件的发布者记录：`PublisherTrust::rememberPluginPublisher(id, keyId)`（QSettings `pluginPublisher/<id>`），
    在面板「安装插件包…」安装成功（签名有效）后写入。
- 插件管理面板新增按钮行：**「插件源…」**（输入并保存源）、**「检查更新…」**（列出可更新/最新；询问后逐个更新并汇总成功/失败）、**「回滚上一版」**（对当前选中插件的最近备份回滚，先停止运行中的插件）。
- 单测：`tests/test_pluginsource.cpp`（43 项：本地目录源、index 解析、checkUpdates、更新 1.0.0→1.1.0、未签名源拒绝、未信任发布者拒绝、发布者不一致拒绝、回滚 1.1.0→1.0.0 与再回滚 1.1.0、无备份失败、源设置往返）。
- ~~未自动测：HTTP 源分支~~ **2026-12-21 已测**：`tests/test_pluginsource.cpp` 用本地 `QTcpServer` 模拟 HTTP 源（`/index.json`、`/srcdemo-1.1.0.xprplugin`、404），覆盖 `fetchIndex` / `checkUpdates` / `updateFromSource` / 404 报错（`[pluginsource]` 61/0）；GUI 按钮点击仍未自动测（代码层已编译）。
- `tests/test_e2e_proc.cpp`（真进程命令→能力 e2e）在受限沙箱（QProcess 管道不可用）会打印跳过并返回 0，桌面/CI 下运行真实进程用例。

## 客户端权限审计与一键诊断包（P2 §4.3 部分，2026-12-20）

- 权限调用审计（`src/xpr/AuditLog.*`）：`RpcDispatcher::checkPermission` 每次「受权限保护的」调用都会发
  `permissionRecorded(pluginId, method, permission, ok)`；`Kernel` 连到 `AuditLog::record`，内存环保留最近 500 条
  （成功与被拒都记）。导出 JSON 字段 `{ts, pluginId, method, permission, ok}`。`PluginManager::auditJson()` 转发。
- 资源峰值：`ProcessHost::resourceUsage()`（Windows：`QueryInformationJobObject` 的 `PeakJobMemoryUsed` /
  `PeakProcessMemoryUsed`，另带 `pid`；非 Windows 或未绑定 Job 时为空/只有 pid）；`Kernel::resourceReport()` 汇总每个插件；
  `PluginManager::resourceReport()` 转发。
- 诊断包（`src/core/Diagnostics.*`）：`exportBundle(zipPath, PluginManager*, error)` 写一个**不压缩（store）ZIP**（UTF-8 文件名，自实现 CRC32），内容：
  - `manifest.json`：schema `tychat-diagnostics/1`、生成时间、appVersion/appDir/platform、每个插件的 id/name/version/type/dir/valid/running/state/pid、信任状态（trusted/changed/storedHash/currentHash，即清单内容指纹）；
  - `audit.json`：客户端权限调用审计（AuditLog 全量 500 条内）；
  - `resources.json`：各插件进程资源峰值；
  - `trace.txt`：各插件日志中含 `[trace]` 的行（需 `--plugin-trace` / `XPR_TRACE=1` 才有内容）；
  - `logs/<插件id>.txt`：每个插件的完整日志。
- 插件管理面板新增按钮 **「导出诊断包…」**：保存为 `*.zip`（默认名 `TYChat-diagnostics-<时间戳>.zip`），成功后提示路径。
- 测试 `tests/test_diag.cpp`（28 项：AuditLog 记录/上限/JSON 字段；buildZip 的 PK 头、文件名、EOCD 与条目数；exportBundle 生成含 4 个 JSON/文本文件的 zip）；
  另用 Python `zipfile` 外部验证生成的 zip 可正常读取/解压（`namelist`、`testzip()`、JSON 解析均通过）。
- ~~局限：本沙盒（workspace-write）里 `QProcess` 管道不可用…审计只存内存（未落盘）…~~ **2026-12-21 已过时/已补**：
  - 成功权限调用 → AuditLog 的真实插件调用链已由 `tests/test_e2e_proc.cpp`（`e2eaudit` 真进程插件：握手回包后调 `HostNotify` → 权限通过 → `AuditLog` 记录 → `Diagnostics::exportBundle` 导出 zip 含 `HostNotify`/`Notify`/`e2eaudit`/`manifest.json`）端到端验证（`[e2e-proc]` 29/0）；
  - 客户端审计已落盘（`AppDataLocation/audit.jsonl` 轮转 + 历史加载，见「客户端审计落盘」节），重启不清。

## 消息右键动作（P2 §4.2，2026-12-20）

- 清单 `contributes.messageActions[]`：`{id, title, permission?}`（`id` 同命令规则 `[a-z][a-z0-9_-]{0,31}`，同插件内重名跳过；
  `title` ≤60 缺省 id）。解析：`Manifest::parseMessageActions` → `Manifest::messageActions`。
- `Kernel::messageActions()`：已授权（声明了 permission 的须已信任且授予）、跨插件同 id 先扫描到者生效；`Kernel::invokeMessageAction(pluginId, action, messageJson, done)`
  发 `HostMessageAction {action, message}`（超时 5 s；未声明/未授权/未就绪返回 false 且不回调；trace 日志 `[trace] → HostMessageAction #id`）。`PluginManager` 门面转发。
- UI：`MainWindow` 的消息列表（`m_chatView`）设 `Qt::CustomContextMenu` → `onChatContextMenu`：右键消息 → 菜单列出所有可用动作（`title`）→
  点击后把消息快照（`id/sender/text/replyTo/via/seq/ts`，由 `MessageModel::messageAt(row)` 取）发给 `invokeMessageAction`；
  返回 `{text}` → `sendTextNow(text)`（当普通消息发送，仍走 Outbound 管道）；`{handled:true}` / 空结果 → 无操作。
- 测试：`tests/test_plugin.cpp::testMessageActions`（解析过滤、权限未授予不列出、授权后列出、跨插件同名先者生效、未就绪/未声明返回 false）。
- 局限：只做了「右键动作」这一半；「角标 / 折叠块 / 链接预览」类结构化渲染扩展点（需要消息级渲染数据契约）仍待设计（建议与 v2 消息卡片一起做）。**2026-12-21 已补**：`body.decor`（badges/fold/linkPreview）+ delegate 专属绘制，见下文对应节。

## 客户端审计落盘（2026-12-20 补）

- `AuditLog(filePath, maxBytes)` / `setFilePath(path)`：可选落盘 JSONL（正式客户端在 `MainWindow` 构造时设为
  `QStandardPaths::AppDataLocation/audit.jsonl`；默认不落盘，测试不触碰用户目录）。
- 写入：每条 `record` 追加一行 `{ts, pluginId, method, permission, ok}`；文件达到 `maxBytes`（默认 1 MiB）时轮转：
  删除 `.2`、`.1`→`.2`、当前→`.1`；历史文件保留 2 个。写失败静默（不阻塞调用）。
- 加载：`setFilePath` 时按 `.2`→`.1`→当前 顺序读回，坏行跳过，只保留最近 500 条（含上一会话历史；诊断包 `audit.json` 即由此内存 json 生成）。
- 测试：`tests/test_diag.cpp`（落盘后新实例读回 3 条、轮转产生 `.1`、合并历史后最近一条为最后一次记录）。

## 只读消息卡片（P2 §4.1 最小版，2026-12-20）

- 协议：消息 `body.card`（`kind=text` 时可选）：`{title?, body?, fields?: [{label, value}]}`，上限 title 120 / body 4000 / fields 20 项 ×（label 40 / value 200），纯文本只读（无按钮/表单/交互）。见 `protocol/docs/plugin-api.md §5`。
- 发送：服务端插件 `host.send(channelId, text, { card: { title, body, fields } })`（内进程核心 `hub.systemMessage(ch, text, card)` 把 card 放进 `body`；进程外 SDK 同签名经 `HostCall Send` 第三参透传）；`sendTo`/`broadcast` 的 `env.body.card` 原样保留。`store` 无需新列（body 以 JSON 存取/转发）。
- 客户端：`Message::card`（`Message::fromEnvelope` 从 `env.body.card` 取 `QJsonObject`，非对象则空）；`MessageModel::CardRole` 暴露原始 `card`；`TextRole/DisplayRole` 把卡片渲染为只读**文本卡片块**（`┌─ 标题` / `│ 正文` / `│ label：value`，按协议上限截断）——复用现有气泡文本渲染，不改 delegate 高度；后续可把 `CardRole` 换成真正的卡片气泡样式。
- 测试：`tests/test_card.cpp`（信封 JSON → Envelope → Message.card → MessageModel 文本块；无 card 文本不变；fields 20/ value 200 / title 120 截断）；`hub/test/kernel-host-api.test.js`（`host.send` 第三参 card 落库/回带、不带 card 时无 `body.card`）。
- ~~未做（等 v2 契约窗口）~~ **已补（2026-12-21）**：按钮 / 表单 / 卡片交互已实现（`HostCardAction` + 弹窗表单）；卡片/装饰专属带框绘制已做（见下文）；仍无按钮高亮/图标级视觉细化。

## 消息渲染装饰 decor（P2 §4.2，2026-12-20）

- 协议：消息 `body.decor`（可选）：`{badges?: [{text}], fold?: {title, text}, linkPreview?: {url, title, description}}`；
  上限 badges ≤4（text ≤24）、fold title ≤80/text ≤4000、linkPreview url ≤500/title ≤120/description ≤300（见 `protocol/docs/plugin-api.md §5`）。
  纯文本只读、宿主不自动抓取 URL（linkPreview 由插件提供文字）。
- 发送：服务端插件 `host.send(channelId, text, card, decor)` 第四参；服务端 SDK `host.send(channelId, text, { card, decor })` 透传；`sendTo`/`broadcast` 的 `body.decor` 原样保留；hub 无新列。
- 客户端：`Message::decor`（`fromEnvelope` 读 `env.body.decor`）；`MessageModel::DecorRole` 暴露原始对象；`MetaRole` 末尾追加角标（`· [已翻译]`）；
  `TextRole/DisplayRole` 末尾追加只读文本块：折叠块 `▸ 标题` + `│ 行`，链接预览 `[链接] 标题` + 描述 + URL（按上限截断）。
- 测试：`tests/test_card.cpp`（decor 解析、MetaRole 角标、TextRole 折叠/预览文本、上限截断）；`hub/test/kernel-host-api.test.js`（host.send 第四参 decor 落库/回带）。
- **2026-12-21 更新**：卡片/装饰专属带框绘制已做（见「卡片 / 装饰专属绘制」节，`TextRole` 已改回纯文本）；**仍缺**：可点击的折叠/展开、链接预览点击。

## 交互式卡片（P2 §4.1 补完，2026-12-21）

- 协议：`body.card.actions`（≤6 个 `{id, label}` 按钮）与 `body.card.form`（≤8 字段：`text`/`textarea`/`checkbox`/`select`，
  `select.options` ≤20；`required`；`submitLabel`/`submitAction`）以及 `card.plugin`（处理交互的插件 id；hub `host.send` 自动补发送方 id）。
  新增 `HostCardAction`（host→plugin）：`{action, messageId, conversationId, values?}` → `{text?}` / `{handled?:true}`（超时 5 s）。
- 客户端 `Kernel::invokeCardAction(pluginId, action, messageId, conversationId, values, done)`（插件未 Ready/未运行返回 false，不回调；trace `[trace] → HostCardAction #id`）；`PluginManager` 转发。
- UI：`MainWindow` 的 `m_chatView` 连接 `clicked` → `onChatClicked`：点击带 `card.actions`/`card.form` 的消息弹出**交互对话框**
  （标题 + 正文 + 按 `form.fields` 生成控件：`text`→QLineEdit、`textarea`→QPlainTextEdit、`checkbox`→QCheckBox、`select`→QComboBox；必填校验；
  底部按钮 = `actions` 的按钮 + 表单提交按钮）；点击按钮/提交 → 收集 `values` → `invokeCardAction` → 返回 `{text}` 则 `sendTextNow(text)`（走 Outbound 管道），失败（插件未运行/超时）`setStatusText` 提示。
- 卡片块（delegate `extraPlainText`）：按钮显示为 `按钮：[批准] [拒绝]`，表单显示为 `表单：原因、环境、强制`；卡片本身仍只读绘制（不就地禁用/回填结果）。
- 测试：`test_card.cpp`（actions/form/plugin 解析、delegate 尺寸与离屏 paint 不崩）；`test_plugin.cpp::testMessageActions` 增加未就绪 `invokeCardAction` 返回 false；hub `test/kernel-host-api.test.js`（host.send 自动补 `card.plugin`）。
- 未做：卡片就地状态更新（点击后按钮禁用/结果回填原消息）；卡片消息的发送方（客户端插件/普通用户）发交互卡片（目前服务端插件 `host.send` 可发；`sendTo`/`broadcast` 需自行填 `card.plugin`）。**截至 2026-12-21 仍如此。**

## 管道超时计数/熔断（2026-12-21）

- `PipelineService`（`src/xpr/PipelineService.*`）：对**管道调用**（`invoke()` 内部以 `track(..., pipelineCall=true)` 标记）做连续超时统计——
  收到 `errors::kTimeout`（-32001）时计数 +1；连续达到 `m_timeoutThreshold`（默认 3）→ 熔断该插件 `m_circuitCooldownMs`（默认 30000 ms），记日志
  `[内核] 管道连续超时 N 次 → 熔断 ...ms`；成功回包（`code==0`）清零计数；非超时错误不计。
- 熔断期间该插件从 `participants()` 中跳过（到期按 `QDateTime::currentMSecsSinceEpoch()` lazy 自动恢复，无需定时器）；调用方仍按 `pass` 放行。
- 可调开关：`setTimeoutCircuit(threshold, cooldownMs)`（测试用小值）；查询：`isCircuitOpen(pluginId)`、`timeoutCount(pluginId)`。
- 测试：`tests/test_circuit.cpp`（连续 2 次未熔断 / 第 3 次熔断 + 日志 / 成功清零 / 到期恢复 / 非超时错误与非管道调用不计）。

## TYCHAT_XPR=0 插件总开关（2026-12-21）

- `PluginManager` 构造时读环境变量 `TYCHAT_XPR`：等于 `"0"` → `m_disabled=true`；`scan()` 返回 0、`scanAsync()` 直接返回、`setDevDirs()` 忽略 → 不会扫描/加载任何插件。
- 主程序其余路径不受影响：`commands()`/`messageActions()`/`plugins()` 为空，`runPipeline` 无参与者 → `pass` 放行，收发消息正常。
- `PluginManager::isDisabled()` 可查询（测试 `tests/test_circuit.cpp`）。

## ChatComposerToolbar 槽位渲染（2026-12-21）

- 清单 `contributes.menus[]` 里 `slot: "ChatComposerToolbar"` 的项投影到 `PluginMenuItem::slot`（门面 `PluginManager::slotItems("ChatComposerToolbar")`）。
- `MainWindow` 在输入区上方加 `m_composerToolbar`（QHBoxLayout，默认隐藏）：`refreshPluginMenu()` 末尾调 `refreshComposerToolbar()`——
  为每个槽位项生成原生 `QPushButton(label)`（tooltip=插件描述；launch 在运行中置灰、stop/restart 在未运行时置灰），
  点击发 `invokeUiAction(pluginId, "ChatComposerToolbar", item.action, {conversationId: m_currentConv})`，返回 `{insertText}` 则插入输入框并聚焦，失败提示状态栏。
- 服务菜单/独立顶级菜单只消费 `slot == MenuServices`（空 slot 视为 MenuServices）的项，工具栏项不再混进服务菜单。
- 测试：`test_plugin.cpp::testComposerToolbarSlot`（投影含 slot；`slotItems("ChatComposerToolbar")` 与 `slotItems("MenuServices")` 各自返回正确项）。

## 折叠块点击展开 / 链接预览点击（2026-12-21）

- `MessageModel`：新增 `FoldExpandedRole`（bool）与 `isFoldExpanded(row)` / `setFoldExpanded(row, bool)` / `toggleFold(row)`——
  按消息 id 记忆展开状态（默认折叠；`setMessages`/`clear` 重置）；
- `MessageBubbleDelegate::extraPlainText(card, decor, foldExpanded)`：折叠态 `▸ 标题（点击展开）`，展开态 `▾ 标题（点击收起）` + `│ 行`；
  布局与绘制都按 `index.data(FoldExpandedRole)` 取状态，因此 `sizeHint` 随展开/收起变化；
- `MainWindow::onChatClicked`：点击带 `decor.fold` 的消息 → `toggleFold` + `doItemsLayout()`（保持滚动位置）；否则若 `decor.linkPreview.url`
  为合法 `http`/`https` → `QDesktopServices::openUrl`（其它协议只提示「已忽略不支持的链接（仅 http/https）」）；
  优先级：卡片 `actions`/`form` 交互 > 折叠切换 > 链接预览（`onChatClicked` 开头不再要求 `m_plugins`，无插件时折叠/链接仍可用；卡片交互在 `m_plugins` 为空时提示「插件系统未启用（TYCHAT_XPR=0）」）。
- 测试：`tests/test_card.cpp`（折叠默认关闭 / 展开后 `sizeHint` 更高 / 再收起恢复 / `setMessages` 重置状态）。

## 卡片动作已处理状态（2026-12-21 补）

- `MessageModel`：新增 `CardDoneRole`（QStringList）、`cardDoneActions(row)`、`markCardActionDone(row, actionId)`（幂等、越界忽略；`setMessages`/`clear` 清空）——按消息 id 在内存中记录已完成的卡片动作（本地状态，不持久化、不跨端）。
- `MainWindow::onChatClicked`：构造交互对话框前按 `doneActions` 过滤——已完成动作不出现、已提交表单（`form.submitAction`）不再出现提交按钮；若无可操作项，继续走折叠/链接点击逻辑。
- 按钮成功回调（`invokeCardAction` 返回 ok）里 `markCardActionDone(row, actionId)` → `dataChanged`；`MessageBubbleDelegate::extraPlainText` 按 `CardDoneRole` 回填 `[✓ label]`、表单 `（✓ 已提交）`；失败不标记。
- 测试：`tests/test_card.cpp`（空初始 / 标记后 `cardDoneActions` 与 `CardDoneRole` 含该动作 / 幂等不重复 / 越界忽略 / `setMessages` 清空 / delegate sizeHint 正常）。

## 客户端插件发送交互卡片（2026-12-21 补）

- `ChatSendAsUser` 支持可选 params `card`（对象）：`RpcDispatcher` 校验后**强制** `card.plugin = 发起插件 id`（忽略插件传入的 plugin），
  经 `HostCallbacks::sendMessage(conv, text, viaPluginId, card, &err)` → `NetClient::sendMessage(..., card)`（Envelope body 带 `card`）→ Hub 落库/转发；
  本地回显 `SessionStore::appendLocal(..., via, card)` 保留卡片。
- Hub 落库/广播保留 `body.card`（≤16 KiB，对象校验）；`host.sendTo`/`host.broadcast` 未填 `card.plugin` 时由服务端内核自动补发送方 id。
- 交互路由：`card.plugin` 指向的插件需在本机运行（客户端 `invokeCardAction`）；客户端插件发出的卡片在未安装该插件的其它端点击会提示插件未运行/未响应。
- 普通用户目前没有「创作卡片消息」的输入 UI（仍只能由插件发出）。
- 测试：`hub/test/hub.test.js`、`hub/test/kernel-host-api.test.js`；客户端路径（RpcDispatcher/NetClient/appendLocal）为编译与审阅验证（需要真实进程插件的 e2e 未做）。

## 普通用户发送只读卡片（2026-12-21 补）

- 输入区新增「卡片」按钮（`m_cardBtn`）→ `MainWindow::onComposeCard()`：对话框填写卡片标题（≤120）、消息正文（≤4000）与最多 3 个字段（label ≤40 / value ≤200）；
  标题/字段至少一项非空才作为卡片发送（否则当普通文本发送）；没有 `actions`/`form`，因此不强制 `card.plugin`。
- `sendTextNow(text, card = QJsonObject())`：Outbound 管道只改写文本、`card` 原样透传 → `NetClient::sendMessage(..., card)` → Hub 保留 `body.card` → 各端渲染；
  本地回显 `appendLocal(..., card)` 保留卡片。交互卡片（按钮/表单）仍由插件发起。
- 测试：无独立 UI 单测（对话框为人工交互）；`test_card.cpp` 覆盖卡片模型/渲染；构建与全量客户端测试通过（0 失败）。

## 官方 Hub 插件接入（2026-12-21）

- 清单（`scripts/package.ps1` 生成 `dist/TYChat-Hub-Plugin/plugin.json`）：新增 `permissions: ["Notify"]` 与 `subscriptions: ["AppReady"]`。
- `client/tools/backend.cpp` 的 RPC 模式：握手后发 `HostLog` 上报「服务端已启动：端口 X，邀请码 Y」；
  `HostWelcome` 记录握手成功；`HostEvent(AppReady)` → `HostNotify`「TYChat 服务端已就绪：端口 X · 邀请码 Y」；仍响应 `HostPing {}`、`HostPipelineInvoke pass`、未知方法 `-32601`、`HostShutdown` 退出。
- 验证：Python 以 `XPR_STDIO=rpc` 驱动重新构建的 `TYChat-backend.exe`（`dist/TYChat-Hub-Plugin`，临时配置 port 18418 / invite E2EINV 起内置 Hub）：PluginHello、HostLog（含 18418）、HostNotify（标题含「服务端」、正文含 18418/E2EINV）、HostPing、未知 `-32601`、HostShutdown 退出码 0 —— 8/8 通过（`dist` 为 gitignore 产物，测试后清理 `settings/`）。

## 主题贡献（contributes.themes，2026-12-21）

- `Manifest`：`ThemeContribution {id, name, base, colors: QHash<字段名, "#rrggbb">}`；`parseThemes()` 只认 19 个 `ThemeColors` 字段、
  校验 `#rrggbb`、非法/空 colors/重名/非法 id 跳过、每插件最多 8 个；`PluginInfo::themes` 投影（`projectToLegacy`）。
- `Theme`（`ui/Theme.*`）：新增 `ThemeEntry {key, label, baseDark, colors}`、`setPluginThemes(list)`、`pluginThemes()`、`setSelectedTheme(key)`、`selectedTheme()`；
  `rebuild()` 在 `m_forced` 之后检查选中插件主题：`baseDark` 选内置深/浅色板再逐字段覆盖；选中的 key 不在列表 → 回退默认跟随系统；
  `setSelectedTheme` 持久化 `QSettings ui/themeKey`（构造时读回）。
- `MainWindow`：菜单栏新增「主题」菜单（`setupThemeMenu`/`refreshThemeMenu`；`refreshPluginMenu` 末尾同步）——「默认（跟随系统）」+ 每个插件的主题
  （`name（插件名）`）；点击 → `Theme::setSelectedTheme` → `Theme::changed` 重绘 + 发布 `ThemeChanged`（payload 增加 `theme` 字段，`mode` 保留）；
  主题为纯配色数据，扫描到合法清单即列出（不要求激活/信任）。
- 测试：`tests/test_plugin.cpp::testThemes`（解析过滤/字段白名单/颜色校验/重名）；`tests/test_theme.cpp`（选择浅/深基底主题、覆盖字段生效、未覆盖字段保持内置色、选中主题被移除回退、非法 key 不崩、恢复默认）。

## 卡片 / 装饰专属配色（2026-12-21 补）

- `MessageBubbleDelegate` 的 `extraHtml(card, decor, foldExpanded, doneActions, bodyColor)` 取代原纯文本 `extraPlainText`：布局与绘制共用同一 HTML（`QTextDocument::setHtml`，
  同样按协议上限截断），使整块可分段着色——
  - 卡片标题：`accent` 色 + 粗体；卡片/装饰外框：`accent` 色圆角框（原 `textDim`）；
  - 字段行：`label` 用 `textDim`、`value` 用气泡正文色；正文 `body` 用气泡正文色（换行 `<br/>`）；
  - 按钮行：未处理 `[label]` 用正文色；已完成 `[✓ label]` 用 `online` 绿色；
  - 表单行：字段名 `textDim`、已提交 `（✓ 已提交）` 用 `online` 绿；
  - 折叠块：`▸/▾ 标题（点击展开/收起）` 用 `accent`；展开正文行 `│ …` 用正文色；
  - 链接预览：`[链接] 标题` 用 `accent`；描述与 URL 用 `textDim`。
- 测试：`tests/test_card.cpp`（`[card]` 50 项，含带卡片/装饰/已处理状态消息的 `sizeHint` 与离屏 `paint` 不崩）；`[render]` 21 项（气泡预览）无回归；客户端全量 **总计失败 0 项**。
- 局限：仍用 Unicode 符号（`▸ ▾ ✓`）而非图标资源；未做像素级颜色断言。

## FileClient 外移（完成，2026-12-29）

- 主程序：删除 `src/core/FileClient.*`、内置附件按钮（📎）、双击文件消息下载、`HostFileUpload/Download` 代理（`HostCallbacks.fileUpload/fileDownload` 与 `RpcDispatcher` 分行）、`FileUploaded`/`FileProgress` 事件发布，以及 `tools/filetest.cpp` 与 `tests/test_fileclient.cpp`；`HostFileUpload/Download` 调用落到未知方法返回 `-32601`（协议常量保留兼容 v1）。
- 宿主只保留：`HostFileService`（会话 `auth.ok` 下发的 host/port/token/maxSize）、`HostFilePickOpen/Save`（系统文件对话框）、`HostFileSendAsMessage`（以当前用户身份发送 `kind=file` 消息）。
- 插件侧（`plugins/file-transfer/client`，`TYChatFileTransfer` 1.1.0）：
  - 上传：`contributes.commands`（`file`，`/file`）与 `contributes.menus`（`slot: ChatComposerToolbar`、`label: 文件`、`action: file`）→ `HostFilePickOpen` → Node HTTP `POST /api/files` → `HostFileSendAsMessage`；
  - 下载：`contributes.messageActions`（`save-file`，「保存文件到…」，权限 `FileTransfer`）→ `HostMessagePickSave`（`HostFilePickSave`）→ Node HTTP `GET /api/files/:id`（`.part` + `Range` 断点续传）；
  - 入站 `kind:file` 消息自动下载到插件目录 `downloads/`；进度/结果用 `UiStatusbarSet` 提示；
  - `HostMessageAction` 的 `message` 投影增加可选 `kind`（`text`/`file`）与 `file`（`{id,name,size,mime?,sha256?}`），供右键动作识别文件消息。
- 发布：`scripts/package.ps1` 把 `plugins/file-transfer/client/` 随包复制到 `dist/TYChat/ExPlugin/TYChatFileTransfer/`，安装包内即带该插件。
- 测试：`plugins/file-transfer/client/test.cjs` 9 项（含 `HostMessageAction(save-file)` → 下载落盘）；客户端全量测试（`[rpc]` 含 `HostFileUpload/Download → -32601`、`[events]` 去掉 `FileUploaded`）通过。
