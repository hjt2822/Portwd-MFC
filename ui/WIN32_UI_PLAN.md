# Win32 C 界面开发计划

> 基准：原单文件高保真原型 `prototype.html`（已完成浏览器功能与分辨率验收，原型文件已于 2026-11-11 清理，实现见 `src/ui/`）
> 视觉方向：深色运维科技风；功能范围：按 `DESIGN.md` 收敛
> 目标产物：单文件 `portfwd.exe`（Win32 纯 C，无第三方 UI 库，无 DLL 依赖）

---

## 1. 目标与非目标

### 1.1 目标

1. 在现有 native 核心之上补齐正式 GUI：连接配置、会话状态、端口转发/SOCKS5 规则、日志、托盘、自启、单实例。
2. 视觉与交互以该原型为唯一基准，允许因 Win32 能力边界做**显式登记**的偏差（见 7.1）。
3. 不破坏 `DESIGN.md` 第 4 节的线程所有权：GUI 线程不接触 `ssh_session`、`ssh_channel`、`SOCKET`。
4. 不阻塞 UI：连接、断开、规则应用、停止均在控制线程执行，UI 只轮询快照与接收日志。

### 1.2 非目标（v1 明确不做）

- 多 SSH 会话 / 多服务器并行。
- 主题切换（仅深色）、界面多语言（仅中文）。
- 自绘无边框窗口（保留为 P7 之后的独立可选项，不纳入 v1 验收）。
- 完整的 UI Automation 可访问性（仅保证键盘可达与 tooltip）。
- 自动更新、安装器、服务模式。
- 修改 Delphi 旧工程；旧工程仅作行为对照。

---

## 2. 现状基线（以代码为准）

| 能力 | 状态 | 证据 |
|---|---|---|
| M0–M3：依赖、配置/DPAPI/RC4、日志、SSH 会话、IOCP、远程转发 | 已完成，8 项 CTest 通过 | `DESIGN.md` 8.1 |
| SOCKS5（CONNECT / AUTH-none） | **已实现**，非文档所称“M4 未实现” | `src/forward.c`、`tests/test_forward.c` |
| 配置读写与旧版迁移 | 已完成 | `src/config.h`、`src/config.c` |
| 日志文件与 sink | 已完成 | `src/log.h`、`src/log.c` |
| 规则热增删 / 单条启停 | **缺失** | `pf_forward_start` 接收不可变规则快照，仅 `pf_forward_set_rule` 可改本地目标 |
| 每规则连接数 / 流量统计 | **缺失** | `forward.h` 只有全局 `pf_forward_active`、`pf_forward_bound_port` |
| 会话详情（指纹 / KEX / 加密 / MAC / 认证） | **缺失** | `ssh_client.h` 只有 `pf_ssh_get_state(state, detail)` |
| `main.c` / `app.c` / `ui/` | **缺失** | `src/` 下无上述文件，`ui/` 仅有原型 |
| 正式构建目标 / 图标 / manifest / 版本信息 | **缺失** | `CMakeLists.txt` 只有测试与 `ssh_test_gui` |
| 托盘 / 开机自启 / 单实例 | **缺失** | 无相关代码 |
| 真实服务器验收 | 未执行 | `38.14.212.62:10532` 不可达 |

**结论**：核心数据面已具备，剩余工作集中在三件事——补 3 个核心 API、建正式 UI 骨架、做平台生命周期集成。`DESIGN.md` 中 M4 状态需在 P0 校准，不得按“M4 未实现”排期。

---

## 3. 关键差距与必须新增的能力

### G1 规则生命周期（阻塞原型“单条启停 / 热增删”）

`pf_forward_start(out, options, rules, count, ...)` 接收**生命周期内不可变**的规则快照；`pf_ssh_set_forwards` 虽支持在 READY 时替换转发表（会先取消全部监听再重新绑定），但 forward 层没有暴露入口。

**方案 A（推荐，v1 采用）**：新增 `pf_forward_apply_rules()`，在 manager 内部做 diff：
- 保持 `rules[]` 顺序即 UI 行顺序；索引统一为**全量索引**（含 SOCKS）。
- 转发规则变化 → 重建过滤后的 SSH 转发表（`pf_ssh_set_forwards`）；已建立的通道按“删除/停用”规则关闭，其余通道保留并继续使用打开时的目标。
- SOCKS 规则变化 → 停止 SOCKS 监听线程并重建；SOCKS 活跃连接随之中断（语义写入日志）。
- 短暂窗口：`pf_ssh_set_forwards` 会取消并重绑全部远程监听，期间新连接可能失败（秒级）。UI 显示“正在应用规则”，日志记录。
- 单条启停 = `pf_forward_set_enabled()`，等价于对单条规则执行上述 diff。

**方案 B（回退，仅当 A 的稳定性测试不达标）**：规则变更时 `pf_forward_stop` + `pf_forward_start`，即会话重连。UI 必须明确提示“应用规则将断开并重连”。

> 不做“每条规则独立 SSH 会话”：与 `DESIGN.md` 已锁定的单会话拓扑冲突。

### G2 每规则统计

新增原子计数器（`InterlockedExchangeAdd64`），计数点放在数据实际跨越的位置：
- 远程转发：`forward.c` 中 channel ↔ relay 的中继处，按规则索引累加。
- SOCKS5：`forward.c` 中 SOCKS 客户端 ↔ 直连通道的中继处，归到 SOCKS 规则索引。
- 字段：`to_remote`、`to_local`（字节）、`active`（当前连接）、`total`（累计连接）、`last_activity_ms`。
- UI 侧 1 Hz 采样差值得到吞吐，40 点折线即原型 sparkline；不使用核心推送。

### G3 会话详情

原型展示了 TOFU 指纹、认证方式、加密、KEX、Keepalive。新增只读快照：

```c
typedef struct {
    pf_ssh_state state;
    char detail[128];
    char hostkey_fp[128];  /* SHA256 指纹，READY 时缓存 */
    char auth[32];         /* "publickey:ed25519" / "password" */
    char kex[64];          /* 取不到则空串 */
    char cipher[64];
    char mac[64];
    unsigned long long connected_ms;
} pf_ssh_info;
void pf_ssh_get_info(pf_ssh *s, pf_ssh_info *out); /* 任意线程，短锁 */
```

`hostkey_fp`、`auth`、`connected_ms` 必须实现。已核对 `third_party/libssh/include/libssh/libssh.h`：0.11.3 提供 `ssh_get_kex_algo`、`ssh_get_cipher_in/out`，**没有 MAC 查询接口**，因此 MAC 固定显示“—”；其余字段取不到时同样留空，不做假数据。

### G4 UI 骨架与平台集成

`app.c`（控制线程 + 快照）、`main.c`（WinMain/单实例/消息循环）、`ui/` 模块、`portfwd` WIN32 目标、`.rc` / manifest / icon、托盘、自启、关机处理，均从零开始。

---

## 4. 已预设的关键决策（开工前可改）

| # | 决策 | 预设 | 理由 / 影响 |
|---|---|---|---|
| D1 | 窗口边框 | **原生边框 + DWM 深色标题栏 + 自绘客户区** | 稳定、保留 Snap/阴影/无障碍；代价是无法 1:1 复刻原型自绘标题栏，品牌名写入 caption，env chip 移入 hero |
| D2 | 规则变更 | **方案 A：增量 apply** | 不重连、贴近原型；失败再回退方案 B |
| D3 | 每规则统计 | **纳入 v1**（核心 P1、界面 P5） | 原型核心列“活跃连接/流量”依赖它 |
| D4 | 最小窗口 | **1000×660 逻辑像素**，不做窄屏堆叠 | 桌面程序；避免原型 900px 以下的移动布局 |
| D5 | 日志控件 | **RichEdit（MSFTEDIT_CLASS）只读 + 内存环形缓冲 2000 条** | 支持颜色、复制、选择；ListBox 无法满足 |
| D6 | 设置 / 新建规则 / 关闭确认 | **顶层 popup + 模态消息循环**，不使用资源对话框 | 深色与视觉完全可控；布局在代码中计算 |
| D7 | 数据来源 | **UI 100 ms 轮询快照**；日志走 `WM_APP_LOG` | 避免为每条连接事件设计回调队列；日志 sink 已具备 |

---

## 5. 架构

### 5.1 线程模型

```
GUI 线程 ──命令──▶ 控制线程(app.c) ──公共 API──▶ pf_forward_manager
   ▲                    │                        ├─ SSH 会话线程（唯一接触 libssh）
   │                    │                        ├─ IOCP 工作线程（socket/relay）
   └── 快照轮询 ─────────┘                        └─ SOCKS 线程
   ▲
   └── WM_APP_LOG（log sink → 日志线程 PostMessage）
```

约束：
- GUI 线程**只**调用 `pf_app_*`（投递命令、读快照），不直接调用 `pf_forward_*`。
- 控制线程串行执行：连接、断开、应用规则、启停规则、退出；`pf_forward_stop` 只在这里调用。
- SSH/IOCP/SOCKS 回调仍然只写日志与内部状态，不 `PostMessage` 到控件、不碰 UI 对象。
- 快照用 SRW 锁保护，临界区只做结构体拷贝；控制线程不与 GUI 线程共享 manager 指针。

### 5.2 app.c 状态机

```
APP_IDLE ──connect──▶ APP_CONNECTING ──READY──▶ APP_ONLINE
   ▲                        │                     │
   │                        └──fail──▶ APP_RETRYING / APP_FATAL
   └──stop done──── APP_STOPPING ◀──disconnect───┘
```

职责：
- 持有 `pf_config`、`pf_forward_manager*`、规则运行时启用位、统计快照。
- 命令队列（mutex + condition variable），命令带序号；界面显示“应用中”直到对应完成。
- 退出：停止接收命令 → 保存配置 → `pf_forward_stop` → 通知 GUI → 线程结束。
- 断线：`PF_SSH_RETRYING` 保留规则启用位；重连 READY 后重新应用启用表。

### 5.3 核心 API 增量（P1 交付）

```c
/* 全量索引（含 SOCKS），顺序即 UI 行顺序 */
typedef struct {
    pf_rule rule;
    int enabled;       /* 运行时开关，不写入 cfg.ini */
} pf_forward_rule;

typedef struct {
    unsigned bound_port;      /* 未绑定为 0 */
    int enabled;
    unsigned long long to_remote, to_local;
    unsigned active, total;
    unsigned long long last_activity_ms;
} pf_forward_rule_status;

int  pf_forward_apply_rules(pf_forward_manager *m,
                            const pf_forward_rule *rules, unsigned count,
                            const char *remote_bind, const char *socks_bind);
int  pf_forward_set_enabled(pf_forward_manager *m, unsigned index, int enabled);
int  pf_forward_get_rule(pf_forward_manager *m, unsigned index,
                         pf_forward_rule_status *out);
```

- `pf_forward_bound_port` / `pf_forward_socks_port` 保留，但索引语义统一为全量索引，内部维护 forward-only 映射；同步更新现有测试与调用点。
- 这些接口只允许控制线程调用（`get_rule` 除外）；在头文件注明。
- 校验规则：最多 64 条、最多 1 条 SOCKS、端口 1–65535、转发规则远程端口不重复；失败返回 -1 且不改动现有配置。

### 5.4 应用退出与停止

`pf_forward_stop` 先停 SSH、再 join SOCKS 线程、再排空 IOCP，可能耗时。UI 在 `WM_CLOSE` 时：
1. 显示“正在停止…”并禁用交互；
2. 控制线程执行 stop；
3. 收到 `WM_APP_STOPPED` 后销毁窗口退出；
4. 超过 20 s 记录 ERROR 并提供“强制退出”（`ExitProcess`，日志已即时落盘）。

托盘“退出”、注销、关机走同一路径；`WM_QUERYENDSESSION` 只保存配置并允许结束，不做长时间阻塞。

---

## 6. 文件与构建变更

### 6.1 新增

| 路径 | 内容 |
|---|---|
| `src/main.c` | `wWinMain`、单实例 mutex、窗口类注册、消息循环、`WM_APP_*` 分发 |
| `src/app.h` / `src/app.c` | 控制线程、命令队列、状态机、快照、配置保存、规则启用位 |
| `src/ui/ui_main.c` | 主窗口、布局计算、hero、状态栏、定时器、DPI 变更、关闭流程 |
| `src/ui/ui_theme.h` / `.c` | 颜色 token、字体创建/销毁、DPI 度量、画笔/画刷缓存、双缓冲工具 |
| `src/ui/ui_controls.h` / `.c` | owner-draw 按钮/分段控件/Tab/开关/输入框包装/Toast/模态 popup/TrackMouseEvent 悬停 |
| `src/ui/ui_rail.c` | 连接卡片、认证切换、浏览、眼睛、会话详情、设置 popup |
| `src/ui/ui_rules.c` | 规则 Tab、ListView、行内操作命中区、右键菜单、新建/删除对话框、空状态 |
| `src/ui/ui_log.c` | 日志环形缓冲、RichEdit 追加、过滤、自动滚动、清空 |
| `src/ui/ui_tray.h` / `.c` | 托盘图标与菜单、`TaskbarCreated`、自启注册表、单实例唤起 |
| `src/ui/ui_ids.h` | 控件 ID、`WM_APP_*` 常量、定时器 ID |
| `res/portfwd.rc` | 图标、版本信息、manifest 引用 |
| `res/portfwd.manifest` | PerMonitorV2 + Common-Controls v6 |
| `res/portfwd.ico` | 多尺寸（16/20/24/32/48/64/256） |

### 6.2 修改

| 路径 | 变更 |
|---|---|
| `CMakeLists.txt` | 新增 `add_executable(portfwd WIN32 ...)`，`-municode`，链接 `pf_core`；`.rc` 的 include 路径与 `ssh_test_gui` 相同；注册 `test_ui` |
| `src/forward.h` / `src/forward.c` | 新增 apply / set_enabled / get_rule；统计计数器；索引统一 |
| `src/ssh_client.h` / `src/ssh_client.c` | 新增 `pf_ssh_get_info` 与 READY 时缓存会话信息 |
| `tests/test_forward.c` | 覆盖 apply 增删改、启停、活跃传输中应用、统计、SOCKS 变更、停止无泄漏 |
| `DESIGN.md` | P0 校准：M4 SOCKS 标记完成；新增 M5 拆解与验收口径 |

新增测试：`tests/test_ui.c`，覆盖端口校验、规则去重、SOCKS 约束、日志过滤、吞吐采样。

### 6.3 不改动

- Delphi 旧工程、`third_party/`、现有 SSH/IOCP/relay 语义、配置文件格式（`ConfigVersion=2` 保持）。
- 不引入新依赖（无 GDI+、无 Direct2D、无第三方 UI 库）。

---

## 7. 视觉落地：原型 → Win32

### 7.1 主题 token

```
背景 #080b0a / 次背景 #0b100e / 面板 #0d1412 / 边线 #1e2a26
正文 #e8f1ec / 次要 #93a79f / 弱化 #647a72 / 表头 #7c9088
主色 #c9f45e（hover 提亮，pressed 压暗）
状态 绿 #54e08a / 琥珀 #f1c453 / 红 #ff6e6e / 青 #66e0c8 / 蓝 #7fb6ff
圆角 10px（卡片）、6px（按钮/输入）、3px（chip）
```

颜色以 `COLORREF`（RGB 宏）集中定义在 `ui_theme.c`，禁止在绘制代码写字面量。

### 7.2 字体与中文（必须实测）

- 标题/品牌：`Microsoft YaHei UI` Semibold（Bahnschrift 不含中文字形，不能直接用于中文标题）。
- 数字与大号数值：`Bahnschrift`（缺失时回退 `Segoe UI Semibold`），仅用于纯拉丁/数字文本。
- 正文：`Segoe UI` → `Microsoft YaHei UI`。
- 等宽数据/日志：`Cascadia Mono` → `Consolas`；P5 实测中文回退；若日志中文不可读，改用 `Microsoft YaHei UI` 并登记偏差。
- 字体按 DPI 与字号缓存；`WM_DPICHANGED` 时全部重建，禁止在 `WM_PAINT` 里创建字体。

### 7.3 控件映射

| 原型 | Win32 实现 | 要点 |
|---|---|---|
| 标题栏（品牌 / env chip / 三键） | 系统标题栏 + `DWMWA_USE_IMMERSIVE_DARK_MODE`（20，Win10 回退 19）；品牌写入窗口标题 | D1 偏差：env chip 移入 hero/状态栏 |
| 左侧 rail 340px | 子窗口 + 自绘卡片；`EDIT` 输入 | 布局由代码计算，不用对话框模板 |
| 分段认证（私钥/密码） | `PF_SEG` owner-draw | 键盘左右切换、焦点框 |
| 主按钮 / 次按钮 / 小按钮 | `BS_OWNERDRAW` + `WM_DRAWITEM` | hover 用 `TrackMouseEvent`，pressed/disabled 三态 |
| 在线徽标 / 状态 chip | 自绘文本 + 圆点 | 颜色随状态，文案与原型一致 |
| 密码眼睛 | owner-draw 按钮 + `EM_SETPASSWORDCHAR` 切换 | 不改变缓冲区内容 |
| Hero（状态环 / 统计 / 迷你折线） | 子窗口 `PF_HERO` 自绘 | 折线用 `Polyline`；40 点 1 Hz；双缓冲 |
| 规则 Tab（带计数） | owner-draw 双按钮或子窗口 | 切换只改模型过滤，不重建窗口 |
| 规则表 | `ListView`：`LVS_REPORT` + `LVS_OWNERDRAWFIXED` + `LVS_SINGLESEL` + `LVS_NOSORTHEADER` | 行高按字体计算；表头 `NM_CUSTOMDRAW` 改色 |
| 行内启停/删除 | 自绘命中矩形 + `NM_CLICK` / 双击 | 命中区随 DPI 缩放；不创建每行按钮 |
| 右键菜单 | `TrackPopupMenu` + `MF_OWNERDRAW` | 深色自绘菜单项；命令与行内按钮共用 |
| 新建规则 Modal | `WS_POPUP` 顶层窗 + 模态消息循环 | 端口预设、预览、校验、Esc 关闭 |
| 日志控制台 | `MSFTEDIT_CLASS` 只读 + `EM_SETBKGNDCOLOR` + `EM_SETCHARFORMAT` | 追加前临时取消只读；2000 条上限；自动滚动可暂停 |
| 状态栏 | 24px 自绘子窗口 | libssh/mbedTLS/IOCP、known_hosts、时钟 |
| 设置 popover | `WS_POPUP` + `WM_KILLFOCUS`/点击外部关闭 | 开关为自绘 toggle |
| Toast | 分层弹窗 + 定时淡出 | 删除撤销入口 |
| 关闭确认 Modal | 同 Modal | 托盘 / 断开退出 / 取消 |

### 7.4 关键技术点与回退

- **DPI**：manifest 用 `dpiAwareness = PerMonitorV2`（保留 `dpiAware=true` 兼容项）；所有尺寸经 `MulDiv(px, dpi, 96)`；`WM_DPICHANGED` 重建字体与布局。
- **深色公共控件**：`SetWindowTheme(h, L"DarkMode_Explorer", NULL)` 覆盖 ListView/滚动条；表头颜色用 `NM_CUSTOMDRAW` 兜底。Win10 部分版本滚动条仍为浅色——接受并登记，不为此引入自绘滚动条。
- **标题栏**：`DwmSetWindowAttribute` 在 Win10/11 上启用深色；不支持的版本保持系统色，不做自绘标题栏。
- **闪烁**：自绘窗口 `WM_ERASEBKGND` 返回 1 并双缓冲；ListView 使用 `LVS_EX_DOUBLEBUFFER`。
- **菜单**：`MENUINFO` 的 `MIM_BACKGROUND` 设深色画刷 + `MF_OWNERDRAW` 项；`WM_MEASUREITEM` 按 DPI 给高度。
- **输入框**：去掉 `WS_EX_CLIENTEDGE`，边框由父窗口绘制；占位文案用 `EM_SETCUEBANNER`；`WM_CTLCOLOREDIT` 返回深色画刷与文字色。
- **快捷键**：Tab 顺序、Enter 触发主按钮、Esc 关闭弹层、Del 删除选中规则（需确认）、Ctrl+C 复制日志。
- **单实例**：命名 mutex + 查找主窗口类名，`WM_APP_RESTORE` 唤起并置前。

---

## 8. 分阶段计划

> 每阶段结束必须“可构建 + ctest 全绿 + 手工验收通过”，不允许跨阶段堆代码。

### P0 基线校准与可启动骨架

范围：
- 校准 `DESIGN.md`（M4 完成、M5 拆解），不改运行行为。
- `main.c` + `app.c` 最小骨架：单实例、主窗口、消息循环、DWM 深色标题、DPI、关闭退出。
- CMake 增加 `portfwd` WIN32 目标；`res/portfwd.rc` + manifest + 占位图标；版本信息。
- 日志 sink 接入 `WM_APP_LOG`，用一个只读 Edit 验证链路。

产出：能启动的空壳窗口 + 日志可见 + 单实例生效。

验收：
- `cmake --build build/app` 无警告新增；`ctest --test-dir build/app --output-on-failure` 仍全部通过。
- `build/app/bin/portfwd.exe` 在 100% / 150% / 200% DPI 下标题栏深色、无错位。
- `objdump -p portfwd.exe` 仅依赖系统 DLL。
- 启动第二个实例时第一个窗口被唤起，不出现两个进程常驻。

### P1 核心能力补口

范围：
- `pf_forward_apply_rules`、`pf_forward_set_enabled`、`pf_forward_get_rule`、索引统一、统计计数器。
- `pf_ssh_get_info`（指纹/认证/时长必做；KEX/加密/MAC 按可用性）。
- 扩展 `test_forward`；新增 `test_ui` 的纯逻辑部分（规则校验、日志过滤、吞吐采样）。

验收：
- 在线状态连续 20 次增删改/启停：无崩溃、无端口泄漏、`pf_forward_active` 与统计最终一致。
- 512 KiB 传输过程中 apply 规则：既有通道不中断，新连接走新规则；删除规则后其通道被关闭。
- 统计字节数与测试端计数一致（±0）；stop 后所有计数归零、线程 join 完成。
- SOCKS 规则删除时活跃连接被关闭并记日志；第二条 SOCKS 被拒绝且错误信息明确。

### P2 主题系统与主窗口布局

范围：
- `ui_theme`（颜色/字体/度量/画刷）、`ui_controls`（按钮/分段/Tab/开关）、主窗口三段布局（rail / hero / rules / console / statusbar 外壳）。
- 双缓冲、最小尺寸、resize 布局、DPI 变更。

验收：
- 1000×660、1280×800、1440×900、1920×1080 四档截图与原型对照：无重叠、无截断、rail 固定 340。
- 100%/150%/200% DPI 下文字与控件不糊、不越界；拖动跨屏后布局正确重算。
- 空规则/空日志状态有占位文案。

### P3 连接配置与会话状态

范围：
- 配置加载/保存、旧版迁移提示、`password_lost` 提示、凭据卡片、私钥/密码切换、浏览对话框、眼睛、连接/断开。
- 控制线程接入 `pf_forward_start/stop`；连接中/重试/致命状态展示；会话详情；设置 popup 三项并持久化。

验收：
- 用 `mock_sshd_run` 通过 GUI 完成密码与私钥连接；READY 后 hero 显示在线、规则自动启动。
- 断开后 UI 回到离线、按钮恢复、规则状态清零；重复连接 10 次无残留线程。
- 密码不写入日志/配置文件明文；`cfg.ini` 迁移后 `ConfigVersion=2`、密码为 DPAPI。
- 错误私钥/错误密码/主机密钥变更分别显示可区分文案；主机密钥变更不提供“忽略”。

### P4 规则页与交互

范围：
- Tab 过滤与计数、ListView 五列（状态/远程/本地/模式/活跃连接/流量/操作）、行内启停与删除、右键菜单、全部启停。
- 新建规则 Modal：端口预设、预览、1–65535 校验、远程端口重复校验、SOCKS 单条限制、非回环绑定警告。
- 删除撤销 Toast；离线编辑只改配置，在线编辑走 apply。

验收：
- 在线连续 20 次新建/删除/启停：界面状态与 `pf_forward_get_rule` 一致，无卡死。
- 规则创建后 `mock_sshd` 侧端口真实绑定；删除后端口释放。
- 输入 `0`、`65536`、重复远程端口、第二条 SOCKS 均被拦截并给出具体原因。
- 非回环 SOCKS 显示琥珀警告并写入 WARN 日志。
- 应用规则期间界面显示“应用中”，不允许重复提交。

### P5 日志、统计与状态栏

范围：
- 日志环形缓冲 2000 条、RichEdit 着色（INFO/连接/规则/错误）、四档过滤、自动滚动暂停、清空。
- 1 Hz 快照采样：运行规则数、活跃连接、吞吐、40 点折线、会话时长；状态栏时钟与组件信息。

验收：
- 1 秒注入 1000 条日志，UI 消息循环不出现 >100 ms 卡顿（用计时日志验证）。
- 切换过滤 <100 ms，清空后内存回落；日志超过 2000 条自动淘汰最旧。
- 吞吐数值与测试端限速值误差可解释；断线后折线归零、时长停止累加。

### P6 生命周期与平台集成

范围：
- 托盘（显示/隐藏、连接/断开、全部启停、退出）、最小化到托盘、气泡提示一次。
- 开机自启写 `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`（引号包裹 exe 路径，无管理员权限）。
- 单实例唤起、关闭确认、`WM_QUERYENDSESSION`、配置保存、日志刷盘、致命错误弹窗。
- `TaskbarCreated` 后重建托盘图标。

验收：
- 托盘菜单全部动作可用；关闭选择“最小化到托盘”后窗口隐藏、进程存活、托盘可恢复。
- 勾选自启后注册表值正确，取消后删除；重启资源管理器托盘图标自动恢复。
- 注销/关机不丢配置、不出现残留监听端口。
- 第二实例唤起并置前；退出后进程、线程、端口、托盘图标全部清理。

### P7 打包与整体验收

范围：
- 图标、版本信息、manifest 定稿；清理调试输出与测试钩子。
- 干净环境运行验证；与原型逐屏对照；键盘与基础可访问性检查。

验收：
- 单 exe + `cfg.ini` 在干净 Windows 10 1809+ x64 启动，仅依赖系统 DLL。
- `ctest` 全部通过；`portfwd` 在 100/150/200% DPI 与双屏拖动下无异常。
- 手工清单：连接、断开、重连、增删规则、SOCKS、日志过滤、托盘、自启、退出，全部通过。
- 与原型对照的偏差清单已登记（标题栏、窄屏布局、日志字体回退等），无未说明差异。

---

## 9. 验收矩阵（跨阶段）

| 维度 | 方法 | 通过标准 |
|---|---|---|
| 构建 | `cmake --build build/app` | 无新增 warning；生成单文件 exe |
| 回归 | `ctest --test-dir build/app --output-on-failure` | 原 8 项 + 新增项全部通过 |
| 规则语义 | 扩展 `test_forward` | 增删改/启停/统计/停止无泄漏 |
| UI 逻辑 | `test_ui`（纯逻辑） | 校验、过滤、采样用例通过 |
| 功能 | `mock_sshd_run` + GUI 手工脚本 | 连接/规则/日志/托盘全链路 |
| 视觉 | 三种 DPI × 四种窗口尺寸截图 | 无重叠/截断，token 一致 |
| 稳定性 | 连续 1000 次连接与规则切换 | 无崩溃、句柄与端口不增长 |
| 安全 | 检查日志与 cfg.ini | 无密码/密钥明文；主机密钥变更即拒绝 |

---

## 10. 风险与缓解

| 风险 | 影响 | 缓解 |
|---|---|---|
| `pf_ssh_set_forwards` 重绑导致短暂连接失败 | 应用规则瞬间新连接被拒 | UI 显示“应用中”；日志说明；失败由 sshd 侧重试；方案 B 兜底 |
| 规则索引重排导致统计/通道归属错乱 | 数据错位、关闭错误通道 | 索引统一 + apply 前快照 diff + 针对性测试（P1 验收） |
| 深色公共控件依赖未文档化行为 | 部分 Win10 版本滚动条/表头浅色 | 表头自绘兜底；接受滚动条偏差并登记；不引入自绘滚动条 |
| DWM 深色标题不支持旧系统 | 标题栏浅色 | 声明最低 Windows 10 1809；不降级自绘 |
| 字体中文回退不佳 | 日志中文显示异常 | P5 实测；回退 `Microsoft YaHei UI`；字体集中管理便于替换 |
| `pf_forward_stop` 耗时阻塞关闭 | 用户以为卡死 | 控制线程执行 + “正在停止” + 20 s 强制退出兜底 |
| 单会话断线影响全部规则 | 用户误判单条故障 | Hero 明确“隧道离线”；规则统一置离线；重连后按启用表恢复 |
| 统计计数器跨线程读写 | 数据竞争 | 只用 `Interlocked*64`；快照读取加短锁；不复用 relay 内部状态 |
| 旧配置密码 DPAPI 解密失败 | 无法连接 | `password_lost` 在凭据卡片显式提示并要求重输，不静默清空 |

---

## 11. 与原型的有意偏差（需在 P2/P7 复核）

1. 标题栏使用系统深色标题栏，不绘制品牌 SVG 拱门与自绘三键。
2. 窗口最小 1000×660，不实现 900px 以下的单列堆叠布局。
3. `Bahnschrift` 仅用于拉丁/数字，中文标题使用 `Microsoft YaHei UI`。
4. 列表滚动条在部分 Win10 版本可能为浅色（系统限制）。
5. 事件驱动由“逐事件动画”改为“100 ms 快照 + 局部重绘”，视觉结果一致但无 CSS 过渡动画；必要的 hover/pressed 过渡由自绘实现。

---

## 12. 开工前待确认

| 项 | 预设 | 若改为 |
|---|---|---|
| D1 窗口边框 | 原生边框 + DWM 深色 | 自绘无边框：需追加 `WM_NCCALCSIZE`/`WM_NCHITTEST`/Snap/阴影处理，风险与工作量显著上升 |
| D2 规则热更新 | 方案 A 增量 apply | 方案 B：接受“应用规则=会话重连” |
| D3 每规则统计 | v1 纳入 | 延后：表格只显示总活跃数与绑定端口，删除流量列 |
| D4 最小窗口 | 1000×660 | 需要窄屏堆叠则追加一档布局与验收 |

> 未收到变更前，按上述预设执行；P0 只做骨架与校准，不触碰核心语义。
