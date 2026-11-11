# SSH 端口转发系统 — 原生重构设计

> 状态：M0–M4 已实现并完成本机测试（8 项 CTest，`forward` 已覆盖 SOCKS5）；真实 SSH 服务器验收未执行（已提供手工验收工具）；M5（Win32 GUI）进行中：P0 骨架、P1 核心 API、P2 主题与主窗口布局已完成，计划见 `ui/WIN32_UI_PLAN.md`
> 旧版：Delphi 7 + VCL + plink/ssh.exe 子进程（`UnitMain.pas`）

## 1. 一句话定位

旧版不是网络程序，是**SSH 子进程的进程管理器 + VCL 壳**：把 `plink.dat` / `ssh.exe` 拉起来，用进程号管理启停，用 `ps -e|grep sshd` 判断连通。

新版是**真正的原生 SSH 客户端**：一条 libssh 会话承载全部规则，IOCP 承担数据面，不再有子进程、plink、进程快照、临时文件。

## 2. 已锁定的决策

| 决策点 | 结论 | 理由 |
|---|---|---|
| SSH 库 | **libssh 0.11.3** | libssh2 只走 `PEM_read_bio_PrivateKey`，读不了 `BEGIN OPENSSH PRIVATE KEY`；libssh 有 `pki_container_openssh.c` |
| IOCP 边界 | **数据面走 IOCP，SSH 传输由 libssh 驱动** | libssh 不暴露传输层 vtable，同一 socket 不能双读 |
| 连接拓扑 | **一条 SSH 复用所有规则** | 资源省、规则热增删、与原版「每规则一进程」相比是实质改进 |
| 加密后端 | **mbedTLS 3.6.7 LTS 静态链接** | 单 exe，无 DLL 依赖；OpenSSL 在 MinGW 下需要 Unix 路径 Perl，本机没有可用的 |
| 配置 | **读旧 cfg.ini → DPAPI 重写** | 平滑迁移，消除固定密钥 RC4 |
| 主机密钥 | **TOFU + known_hosts** | 可复用 OpenSSH 的 known_hosts 文件 |
| SOCKS5 绑定 | **默认 127.0.0.1** | 防止开放代理 |
| 界面 | **Win32 原生 GUI（纯 C）** | 与 IOCP 同进程，无额外依赖 |
| 工程位置 | 原定 `native/`，旧工程不动 | 旧工程已不再保留，残留的空 `native/` 目录已于 2026-11-11 删除 |
| 保留功能 | 密码认证、SOCKS5、开机自启、托盘 | — |
| 删除功能 | 重启服务器、plink、`KillParentProcess`、`stat.ini` 探测 | 危险且不再需要 |

## 3. 分层

```
src/
  main.c            WinMain、单实例、消息循环
  app.c/h           应用状态机、命令投递
  config.c/h        cfg.ini 读写、旧格式迁移
  legacy_rc4.c/h    旧版 RC4 的逐字节复刻（仅迁移用）
  pf_dpapi.c/h      CryptProtectData / CryptUnprotectData
  log.c/h           文件日志 + UI 异步投递
  ssh_client.c/h    libssh 会话线程、认证、known_hosts、keepalive
  forward.c/h       tcpip-forward 规则、SOCKS5 监听、通道生命周期
  iocp.c/h          IOCP 引擎：ConnectEx / 接管已连接 socket / WSARecv / WSASend
  relay.c/h         通道↔socket 中继、背压
  ui/               Win32 窗口、ListView、日志、托盘、自启
tests/
  probe_ssh.c       M0 验证：ed25519 加载、会话配置
  mock_sshd.c       自包含 libssh 服务端（测试用）
tools/
  build_deps.sh     zlib / mbedTLS / libssh 静态构建
```

> 实际实现：SOCKS5 状态机、监听线程与 CONNECT 处理位于 `src/forward.c`（`socks_thread`），未单独拆出 `socks5.c`；回环测试见 `tests/test_forward.c`。

## 4. 线程与所有权（不可违反）

```
GUI 线程 ──命令队列──▶ SSH 会话线程 ──无锁队列──▶ IOCP 工作线程
   ▲                        │                          │
   └────WM_APP_LOG──────────┴──────完成包───────────────┘
```

**所有权规则**

1. `ssh_session` 及其全部 `ssh_channel` **只允许 SSH 会话线程触碰**。
2. `SOCKET` 及其缓冲区 **只允许 IOCP 工作线程和提交方触碰**。
3. 唯一的跨界对象是**每连接无锁队列**与**已投递的 WSASend 缓冲区**。
4. GUI 线程不直接操作任何套接字或 SSH 对象；只收 `WM_APP_*` 消息。

违反任意一条，竞态无法用锁补救，必须改结构。

**IOCP 参数**

- 每连接 16KB 缓冲块，最多 4 个预投递
- 发送积压 > 256KB 停止 `WSARecv`（背压）
- 工作线程数 `min(4, 核数)`
- `TCP_NODELAY` 开启，监听 backlog 64

## 5. 数据流

### 5.1 远程转发（旧版 `-R 0.0.0.0:远程:127.0.0.1:本地`）

```
sshd 接受远程连接
   └─▶ 发起 forwarded-tcpip（通道请求）
         └─▶ SSH 线程 accept 通道
               └─▶ 向 IOCP 提交 ConnectEx(127.0.0.1:本地)
                     └─▶ 双向中继：channel ⇄ socket
```

与旧版差异：最终拨号由我们完成，因此可按连接统计、可配置目标、可做超时。

### 5.2 SOCKS5（旧版 `-D`）

```
SOCKS 线程（非阻塞 select）接受连接并完成 no-auth 握手
   └─▶ 解析 CONNECT（IPv4/域名/IPv6）
         └─▶ SSH 线程：ssh_channel_open_forward(目标)
               └─▶ 成功：SSH 线程回送 SOCKS 应答
                     └─▶ pf_iocp_attach 接管客户端 socket，进入同一中继
               └─▶ 失败：SOCKS 线程回送失败码并关闭客户端
```

- 仅 CONNECT/AUTH-none；BIND/UDP ASSOCIATE 返回 0x07，未知地址类型返回 0x08。
- 全进程最多一个 SOCKS 监听；默认绑定 `127.0.0.1`（`pf_forward_start` 的 `socks_bind` 参数），非回环绑定写警告日志。
- 握手指令与请求按“还缺多少字节”精确读取，不会吞掉 CONNECT 之后紧跟的载荷。
- 最多 48 个并发握手；同时在途的直连请求受 `pf_ssh_direct_open` 的 32 个上限约束，超出时立即回失败码。
- 停止顺序：先停 SOCKS 接受并 join 线程，再 `pf_ssh_stop()` 投递所有未决直连结果，最后 `pf_iocp_stop()`；token 不会先于结果释放。

## 6. 配置迁移

旧 `cfg.ini` 结构：

```
[frmMain]
SSHIp / SSHPort / SSHPass(RC4) / SSHPriKey / SSHPubKey(RC4)
RemotePortN / LocalPortN          N = 0..63
```

迁移步骤：

1. 用旧密钥 `ASDL2R4EUIBN6K3HZIYWEN92NLH243DF35KD8` 解 RC4，**逐字节复刻 Delphi 的 1-based 索引与 `Copy(Text,c,2)` 语义**（已核对源码，存在越界偏移，必须按原样实现）。
2. 解密结果用 `CryptProtectData` 重新加密，Base64 后写回同名键。
3. 写入 `ConfigVersion=2`；再次启动见版本 2 则不再尝试 RC4。
4. `SSHPubKey` 旧语义不明（写入 known_hosts 的 128 位十六进制），迁移时丢弃并记日志。

## 7. 安全

- 密码：DPAPI（用户 + 机器绑定），不再使用固定密钥
- 主机密钥：TOFU，不匹配时拒绝连接并提示用户手动处理，**不提供“忽略”按钮**
- SOCKS5：默认仅回环；绑定非回环时必须在日志中显式警告
- 日志：不记录密码、私钥、通道内容
- 删除「重启服务器」：该功能以 root 身份执行 `sed` + `reboot`，不再保留

## 8. 里程碑

| 阶段 | 内容 | 验收 |
|---|---|---|
| M0 | 静态依赖构建 + probe | ✅ `probe_ssh` 加载 ed25519 成功，仅依赖系统 DLL |
| M1 | 配置、DPAPI、RC4 迁移、日志 | 单元测试覆盖旧 cfg 解密 |
| M2 | libssh 会话：认证、known_hosts、keepalive | ✅ mock sshd 握手、密码/公钥、断线重连、命令取消 |
| M3 | IOCP 引擎 + 远程转发 | ✅ 回环中继、背压、半关闭、重连、规则改指向 |
| M4 | SOCKS5 | ✅ 实现并完成回环测试；真实服务器 curl 经代理的人工验收并入 M6 |
| M5 | Win32 GUI、托盘、自启 | 与旧版界面对照（计划见 `ui/WIN32_UI_PLAN.md`） |
| M6 | 打包、文档、迁移验证 | 单 exe 在干净机器可运行 |

### 8.1 本地验收记录（2026-11-05）

`ctest --test-dir build/app` 共 8 项，全部通过（约 12 s）：

- `iocp`：ConnectEx 成功/拒绝、二进制双向回显（3×队列容量+173 字节）、慢消费者、半关闭、16 轮取消后操作计数归零、relay 计数归零。
- `forward`：固定/临时端口注册、512 KiB 并发收发逐字节校验（跨多个 SSH 帧，每连接独立种子）、半关闭 EOF、拒绝目标只关闭自身通道、SSH 断线时在途连接关闭且重连后重新绑定、规则目标切换、8 轮短连接、停止于活跃传输且无 relay 泄漏、停止后无重连；SOCKS5 的 IPv4/域名 CONNECT、拒绝目标返回 5、无 no-auth 方法拒绝、失败后 SSH 会话存活、relay 归零。
- `ssh_client`：密码/公钥认证、keepalive、命令输出/退出码/取消。
- 其余：`legacy_rc4`、`dpapi`、`util`、`config`、`log`。

**未执行**：真实 SSH 服务器（`38.14.212.62:10532` 仍不可达）、非回环远程监听、Windows 服务/托盘/正式 GUI、真实服务器上的 SOCKS5（curl 经代理）、长时间稳定性与多规则大并发。

### 8.2 真实服务器手工验收工具（2026-11-06）

真实服务器无法由自动化环境代表用户验收，因此提供两个只读、不落盘凭据的工具：

- `build/app/bin/ssh_test_gui.exe`（Win32 GUI）：填写主机、端口、用户名、密码后点击“测试连接”。密码只存在于编辑框和 libssh 的零化副本中，不写文件；首次连接按 TOFU 把主机密钥写入 `%USERPROFILE%\.ssh\known_hosts`，界面显示该路径。勾选“远程转发”后填写远程端口（0 = 服务器分配）与本机目标端口，即建立真实规则并把服务器连接转发到本机服务；可选“监听 0.0.0.0”（需要 sshd 开启 GatewayPorts，界面会警告）。勾选“SOCKS5 代理”并填写代理端口后，本机可用 `curl --socks5-hostname 127.0.0.1:端口` 连接远端目标；代理只绑定 127.0.0.1、无认证。日志区显示连接/重连/转发绑定/失败状态，密码不会进入日志。
- `build/app/bin/real_check.exe`（命令行）：主机、端口、用户、密码只从环境变量 `PF_TEST_HOST` / `PF_TEST_PORT` / `PF_TEST_USER` / `PF_TEST_PASSWORD` 读取，`PF_TEST_KNOWN_HOSTS` 可指向临时文件。它通过同一个 SSH 会话在服务器端执行 `bash /dev/tcp` 回环客户端，经转发通道与本地回显服务完成 9 字节精确回显和 64 KiB（md5 校验）往返，并验证 known_hosts 在两次会话间不重复写入。要求服务器有 `bash`、`dd`、`tr`、`md5sum`；缺少时数据面检查标记为 SKIP。

GUI 自身已用 `mock_sshd_run.exe` 做回环自动验收：窗口创建、密码认证、READY、远程转发绑定、日志显示、WM_CLOSE 停止均通过；未访问真实服务器。界面扩展为真实转发规则 + SOCKS5 端口后，代码已完成构建与 CTest 覆盖（数据面），GUI 端的端到端自动化复测尚未重新跑完，交付前需补跑。

`pf_forward_exec()` 是上述工具新增的会话内一次性命令接口，复用 `pf_ssh_exec` 的队列与超时语义；它不改变“只有会话线程接触 libssh”的约束。

### 8.3 P1 核心 API 验收（2026-11-06）

`ctest` 仍为 8 项全绿；`forward` 新增覆盖：

- 全量索引：0/1 为转发行、2 为 SOCKS 行；`pf_forward_bound_port` 与 `pf_forward_get_rule` 使用同一索引。
- 统计：`to_remote`/`to_local` 与 512 KiB 测试载荷逐字节相等、`total` 恰好 +1、`last_activity_ms` 非零，未知索引拒绝。
- 在线应用：禁用/启用行后重绑且其余行继续转发；活跃连接下改本地目标不触发重绑、既有通道不中断；20 次连续启停后重绑正常、无 relay 泄漏。
- 校验：重复远程端口、第二条 SOCKS、local_port=0、NULL 行、未知索引均被拒绝，且现有规则不受影响。
- SOCKS：改端口、禁用（同时关闭其活跃中继）、重启均无需重连 SSH；SOCKS 行不可被 `pf_forward_set_rule` 重定向。
- `pf_ssh_get_info`：READY 状态、认证方式、SHA256 指纹、KEX、加密算法、会话时长；MAC 因 libssh 0.11 无查询接口保持为空。

### 8.4 P2 主题与主窗口布局验收（2026-11-06）

新增 `src/ui/ui_theme.{c,h}`（颜色/字体/metrics、GDI 绘制工具、单窗口双缓冲）、`src/ui/ui_controls.{c,h}`（按钮/分段/Tab/开关/徽标/输入框等原语）、`src/ui/ui_main.{c,h}`（窗口过程、布局、rail/hero/rules/console/status 外壳、64 行日志环形缓冲）；`main.c` 只保留单实例、窗口生命周期与消息循环。

- 构建：`cmake --build build/app` 无警告；`ctest` 8/8 通过（P1 数据面未受影响）。
- 布局：rail 固定 340 逻辑像素；stage padding 16、gap 12、hero 94（窄窗折行为 162）、console `clamp(客户端高 27%, 160, 220)`、状态栏 24。
- 响应式：窗口宽 <1140 逻辑像素时 hero 折成两行（身份+按钮 / 四项统计整行），避免 1000×660 下副标题与统计值被省略号或裁切。
- 截图对照：1000×660、1180×760、1280×800、1440×900、1920×1080（本机 125% 缩放，物理像素为 1.25×）均无控件重叠或文字截断；本机实测深色标题栏像素为 `RGB(8,11,10)`。
- 行为：第二实例启动后立即退出并唤起首实例；`WM_CLOSE` 先停日志 sink 再释放队列中堆文本，日志以“界面关闭”收尾；空规则/空日志占位文案正常。
- 未验证：150%/200% 真实系统缩放无法在本机切换（需重新登录或换显示器），仅完成静态审计——所有几何常量均经 `pf_ui_px()` 换算，字体按 DPI 重建，未发现固定像素尺寸；本机工作区 1536×808，大于屏幕的窗口是在临时提高分辨率并用 `SWP_NOSENDCHANGING` 绕过 max track 后采集的截图，未改动产品代码。

### 8.5 P3 连接配置与会话状态验收（2026-11-06）

新增 `src/app.{c,h}`：GUI 线程只调用 `pf_app_*`，控制线程独占 `pf_forward_*`/libssh；16 槽命令队列（CONNECT/DISCONNECT/SAVE）用 `CRITICAL_SECTION` + `CONDITION_VARIABLE` 保护，快照每 100 ms 发布。`ui_main.c` 增加可编辑服务器地址/端口、私钥/密码分段、私钥浏览、密码显隐、主操作按钮、会话详情、独立设置窗口与错误文案映射。

- 构建：`cmake --build build/app` 无警告；`ctest` 8/8 通过。
- 关键修复：控制线程原用 `while (!stop && 队列空) SleepConditionVariableCS(...,100)`，超时后条件仍真而无限等待，只有新命令才采样，导致连接成功后 UI 永远停在“正在连接”。改为单次等待，100 ms 超时即向下采样并发布快照。
- 密码连接：`mock_sshd_run.exe`（root/s3cret）+ GUI → READY；hero“隧道在线”、规则 0/0、会话详情 SHA256 指纹/密码/加密/KEX/keepalive 正常；断开后 hero 离线、按钮恢复“建立 SSH 会话”、规则计数清零。
- 规则自动启动：预置 `RemotePort0=22123/LocalPort0=18080` 的 cfg.ini，READY 后 hero 运行规则 1/1、规则页脚“共 1 条 · 1 条运行”；断开后变 0/1。
- 私钥连接：libssh 测试密钥 `id_ed25519` → `publickey:ssh-ed25519` 在线；不存在的路径 → “无法读取私钥文件”；非法内容 → “无法解析私钥”。
- 错误区分：错误密码 → “密码错误：服务器拒绝了该密码”；主机密钥变更（隔离 `USERPROFILE` 预置旧 key）→ “主机密钥已变更，已拒绝连接（不提供忽略）”，界面无忽略入口。
- 稳定性：GUI 连续 10 次连接/断开，线程数 9→9，日志 10 次启动/10 次断开，无 WARN 残留。
- 密码安全：cfg.ini 为 `ConfigVersion=2`、`SSHPassEnc` 为 DPAPI 密文（entropy `PortForwardNative/v2`），DPAPI 解码验证为 `s3cret`；日志不含明文密码；损坏密文时显示“旧密码无法解密，请重输”。
- 迁移：无 `ConfigVersion` 的旧 cfg 载入后立即写回 v2，页脚“已迁移旧版 cfg.ini · 密码已加密”。
- 设置：三项（开机自启/最小化到托盘/断线自动重连）位于独立顶级弹出窗口（类 `PortFwdSettingsWindow`，owner 为主窗口，样式 `WS_POPUP` + `WS_EX_TOOLWINDOW` + `WS_EX_NOACTIVATE`，`CS_DROPSHADOW`，`SetWindowRgn` 圆角），锚定在“设置与托盘”按钮上方，复用 100 ms 快照与既有 SAVE 路径。自动化验证 125% DPI 下窗口矩形 `(33,663)-(422,868)`、系统阴影窗口 `SysShadow` 存在；三项初始 1/0/1 依次点击后落盘为 `AutoStart=0`、`StartMinimized=1`、`AutoReconnect=0`。关闭路径：再次点击设置按钮、Esc、点击主窗口其他区域、移动或缩放主窗口均隐藏（`WM_KILLFOCUS` 也隐藏）；行点击不抢焦点，主窗口 Esc 仍有效。
- DPI：本机 125%（120 DPI）下密码/私钥两种认证态、独立设置窗口、在线/失败 hero 截图无重叠或截断。

### 8.6 P4 规则页与交互验收（2026-11-06）

`ui_main.c` 规则区改为端口转发 / SOCKS5 双 Tab，行内展示状态灯、远程/本地端口、模式、活跃连接数、流量与启停/删除按钮；新增新建规则 Modal（`PortFwdRuleDialog`，460×380 逻辑像素，模态消息循环）、删除撤销 Toast（`PortFwdToastWindow`，6 秒）与右键菜单（`PortFwdMenuWindow`，176×80）。规则命令全部经 `pf_app_*` 交给控制线程，运行态启用位只存在内存（`g_rule_bits`），不写入 cfg.ini。

- 构建：`cmake --build build/app` 无警告；`ctest` 8/8 通过。
- 离线校验：重复远程端口 → “该远程端口已有转发规则”；本地端口越界/非数字 → 输入框标红并提示 1–65535；SOCKS 第二条 → “只能创建一条 SOCKS5 规则”；SOCKS 绑定非回环 → 创建时告警。
- 创建与落盘：规则写入 `[frmMain]` 的 `RemotePortN/LocalPortN`，重启后仍在；规则页脚计数与 Tab 计数同步。
- 删除：行内删除立即从列表移除并弹出“已删除规则 · 撤销”；撤销恢复原索引与原启用位；7 秒后 cfg.ini 中该条真正移除。
- 离线启停：拒绝并记录 WARN“请先建立 SSH 会话再启停规则”，不会把启用位落盘。
- 在线（mock sshd）：连接后 2 条规则均为“运行”，服务器侧绑定 `0.0.0.0:443`、`0.0.0.0:8080`；行内停止一条后 `rule_enabled` 1/2、日志“规则已停止（索引 0）”；“全部启动”恢复 2/2 并输出“已启动全部规则（2 条）”。
- 右键菜单：真实鼠标点击曾被窗口激活流程吞掉，合成消息又被 `TrackMouseEvent` 的 `WM_MOUSELEAVE` 清空 hover。改为 `WM_MOUSEACTIVATE` 返回 `MA_NOACTIVATE`，并用 `WM_LBUTTONDOWN/UP` 的 lparam 坐标做命中（新增 `menu_item_at`），不再依赖 hover；复测删除菜单项生效。
- 偏差：规则表与日志区均为自绘控件（非计划中的 ListView / RichEdit），以保持一致的主题与无第三方依赖；交互与验收口径不变。

### 8.7 P5 日志与统计验收（2026-11-06）

`ui_main.c` 增加 2000 行日志环形缓冲、四级过滤（全部/连接/规则/错误）、自动滚动开关（暂停时保持阅读位置，滚轮查看历史）与清空；状态区按 1 Hz 采样运行规则数、活跃连接、吞吐（B/s、KB/s、MB/s）与 40 点、按窗口峰值归一化的吞吐折线；状态栏显示时钟与 libssh/mbedTLS/数据面组件信息。

- 过滤：错误过滤仅显示 WARN“请先建立 SSH 会话再启停规则”；规则/连接过滤各显示对应动作行；无匹配时显示“该过滤下暂无日志”。
- 自动滚动：点击后显示“已暂停”，暂停期间新行不改变阅读位置；恢复后回到最新；滚轮上滚查看历史，回到顶部恢复自动滚动。
- 清空：立即清空并写入“已清空日志”。
- 在线统计（mock sshd + 回环流量 640 KB）：运行规则 2/2、活跃连接 1、吞吐采样 149.9–164.7 KB/s、规则流量 640.0 KB、会话时长 00:00:07→00:00:09 递增；断开后吞吐 0 B/s、运行规则 0/2、时长归零。
- 缓冲上限与“1000 条/秒注入不卡顿”未实测（无注入钩子；P7 要求清理测试钩子）。
- 偏差：日志区自绘，RichEdit 的折叠/多选等能力不在本期范围。

### 8.8 P6 托盘与进程生命周期验收（2026-11-06）

新增 `ui_tray.c/.h`：`Shell_NotifyIconW` 托盘图标与原生菜单、一次性气泡、`HKCU\...\Run` 自启、`TaskbarCreated` 重建、单实例唤起、关闭三选一确认（`PortFwdCloseWindow`）与 `WM_QUERYENDSESSION` 保存。

- 托盘图标：`Shell_NotifyIconGetRect` 返回 0 且 rect 有效；右键菜单可弹出，离线时“全部启动/停止规则”置灰。
- 最小化：设置开启“最小化到托盘”后，`WM_SYSCOMMAND/SC_MINIMIZE` 使窗口隐藏、进程存活；托盘双击消息恢复显示。
- 关闭选择“最小化到托盘”：窗口隐藏、进程存活，托盘消息可恢复；选择“断开并退出”：主窗口销毁、进程退出、托盘图标移除（`Shell_NotifyIconGetRect` 返回 E_FAIL）。
- 单实例：第二个 `portfwd.exe` 立即退出，首实例窗口可见且位于前台。
- TaskbarCreated：投递注册消息后托盘图标仍可定位（重建成功）。
- 关机：`WM_QUERYENDSESSION` 返回 TRUE，`StartMinimized=1` 落盘。
- 偏差：右键菜单为系统原生菜单，浅色外观不受深色主题控制；气泡每进程仅展示一次（防打扰）。

### 8.9 P7 定稿与最终验收（2026-11-06）

- 构建：全量编译 0 个编译警告；`ctest` 8/8 通过（iocp/forward/legacy_rc4/dpapi/util/config/log/ssh_client）。
- 版本：`FileVersionInfo` 读取为 2.0.0.0，产品名、描述、版权齐全。
- 图标：`portfwd.ico` 含 16/24/32/48/64/256 六个尺寸（缺 20×20，Windows 取邻近尺寸缩放）。
- manifest：exe 内可检出 `PerMonitorV2` 与自定义程序名；125% 缩放下窗口按 1.25 缩放（DPI=120），PerMonitorV2 生效。
- 依赖：`objdump -p` 显示仅依赖系统 DLL（KERNEL32/USER32/GDI32/COMCTL32/SHELL32/ADVAPI32/dwmapi/comdlg32/WS2_32/CRYPT32/bcrypt/IPHLPAPI/msvcrt），无第三方运行库 DLL。
- 清理：P4 期间新增的 DBG 临时日志已全部移除；`src` 内无测试钩子/TODO/FIXME。`log.c` 保留 `OutputDebugStringA`（日志输出端，非调试残留）。
- 逐屏对照：主界面、规则页、日志区、设置浮层、关闭确认与托盘菜单均以 1180×760 截图与设计原型对照，布局、文案与状态一致；托盘菜单为系统原生外观。
- 链接警告：`ld.exe: .rsrc merge failure: multiple non-default manifests`（portfwd.exe 与 ssh_test_gui.exe 各一条）。根因是 MinGW GCC 无条件链接 `default-manifest.o`，与 `res/portfwd.rc` 的自定义 manifest（ID 1）冲突；最终 exe 保留自定义 manifest 与版本资源，功能不受影响，属工具链行为且无官方链接开关可关闭。
- 偏差清单：
  1. 规则表与日志区为自绘控件（非 ListView / RichEdit）。
  2. 托盘右键菜单为系统原生菜单（浅色）。
  3. 图标缺 20×20 尺寸。
  4. 关闭按钮始终弹出三选一确认；“最小化到托盘”设置仅决定最小化按钮是否隐藏到托盘。
- 未验证项（如实标注）：
  1. 真实服务器 `38.14.212.62:10532` 当前不可达，真实 SSH 会话与真实端口转发未验证；全部在线验收使用 `mock_sshd`。
  2. 100%/150%/200% 系统 DPI 与双屏拖拽未执行（当前环境为 125% 单屏）。
  3. “干净机器/全新用户”部署未执行，以单 exe + 系统 DLL 依赖分析替代。
  4. 日志 1000 条/秒注入与 UI 卡顿计时未实测。
  5. Explorer 真实重启未执行，以 `TaskbarCreated` 合成消息验证重建路径。

### 8.10 主题系统验收（2026-11-06）

`ui_theme.h/.c` 新增 `pf_theme_kind`（林绿 / 海洋 / 云白）与 `pf_theme_apply()`：只替换 `pf_theme_cur` 的 COLORREF 字段，字体、DPI 缩放与圆角保持不变；设置浮层新增第四行“主题”，3 个 chip 与既有开关走同一条 `ui_save_settings()` 落盘路径，cfg.ini 新增 `Theme=0/1/2`。

- 构建：全量编译 0 个编译警告；`ctest` 8/8 通过。
- 切换：chip 选中态与客户区即时变化；cfg.ini 依次写出 `Theme=2 → 1 → 2`，重启后自动加载云白主题，切回林绿后写回 `Theme=0`。
- 标题栏：DWM `DWMWA_CAPTION_COLOR`/`DWMWA_TEXT_COLOR` 与主题同步（深色 `DWMWA_USE_IMMERSIVE_DARK_MODE=1`，云白为 0）；屏幕采样标题栏像素为 `#F0F3F6`（云白）与 `#070B12`（海洋）。
- 一处修正：`WM_CREATE` 阶段设置 DWM 属性会被系统忽略，改为 `pf_theme_apply()` 在首帧（`ui_ensure_loaded`）即使主题未变也重新调用 `apply_frame()`，标题栏才随主题生效。
- 控件死色清理：开关 on-track、danger hover、badge 三组（on/busy/error 的底色/描边/文字）共 11 处硬编码 RGB 改为 token。
- 一处修复（2026-11-09，真实鼠标点击主题 chip 无响应）：浮层的 `WS_EX_NOACTIVATE` 只阻止窗口激活，并不阻止键盘焦点转移；真实点击使焦点离开主窗口，主窗口 `WM_KILLFOCUS` 在 `WM_LBUTTONUP` 到达前就隐藏了浮层。修复为浮层 `WM_MOUSEACTIVATE` 返回 `MA_NOACTIVATE`，且主窗口 `WM_KILLFOCUS` 在焦点落到 `g_settings_window` 时不隐藏浮层。此前自动化用 `PostMessage` 合成点击不迁移焦点，故未暴露该问题；改用真实鼠标操作复测后，浮层保持可见、点 chip 后 cfg.ini 的 `Theme` 由 0 变 1，`ctest` 8/8 仍通过。
- 偏差：Windows 10 不支持 `DWMWA_CAPTION_COLOR`(35)/`DWMWA_TEXT_COLOR`(36)，在 Win10 上标题栏保持系统默认色，深色模式仅走属性 20。

### 8.11 VS2022 / MSVC 构建支持（2026-11-06，本机未验证）

`CMakeLists.txt` 增加 `if(MSVC)` 分支，并新增 `cmake/third_party_msvc.cmake`、`cmake/mbedtls_msvc_config.h`：MSVC 下不使用 `third_party/` 里的 MinGW 导入库，而是从 `third_party/src` 的 zlib 1.3.1、mbedTLS 3.6.7、libssh 0.11.3 源码重建静态依赖并静态链接进 `portfwd.exe`。

- 运行库：`CMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded$<$<CONFIG:Debug>:Debug>`（`/MT`），并置 `CMAKE_POLICY_DEFAULT_CMP0091=NEW`，使 zlib/mbedTLS/libssh 子项目也使用同一运行库。
- 依赖选项：`BUILD_SHARED_LIBS=OFF`、`WITH_MBEDTLS=ON`、`WITH_ZLIB=ON`、`WITH_SFTP=ON`、`WITH_SERVER=ON`（`tests/mock_sshd.c` 需要服务端 API）、`WITH_GSSAPI/GCRYPT/NACL/PCAP/EXAMPLES=OFF`、mbedTLS `ENABLE_PROGRAMS/TESTING=OFF`。
- 关键点：libssh `ssh_init()` 在 Windows 后端必须注册 winlocks 回调，故 mbedTLS 需启用 `MBEDTLS_THREADING_C` 与 `MBEDTLS_THREADING_ALT`（`mbedtls_msvc_config.h` 通过 PUBLIC 编译定义传播到 libssh），否则 `crypto_thread_init()` 返回 `SSH_ERROR`。
- 关键点：zlib 1.3.1 的 `cmake_minimum_required(VERSION 2.4.4...3.15.0)` 在 CMake 4.x 下被拒绝，需临时 `CMAKE_POLICY_VERSION_MINIMUM=3.5`；libssh 的 `FindZLIB`/`FindMbedTLS` 通过预置缓存变量加包装 `ZLIB::ZLIB`、`MbedTLS::*` 目标指向源码构建产物。
- 工程选项：MSVC 下 C 源用 `/W3 /utf-8`（用 `COMPILE_LANGUAGE:C` 限定，避免传给 `rc.exe`）；`/ENTRY:wWinMainCRTStartup`；RC 引用目录用 `/I`；`_CRT_SECURE_NO_WARNINGS`、`_CRT_NONSTDC_NO_WARNINGS`。
- 验证状态：本机未安装 VS2022 / Windows SDK / MSVC（`cl` 不存在），MSVC 分支未在本机编译、链接或运行；已完成的是 CMake 脚本解析检查（模块可被 include 执行到 `add_subdirectory`）与 MinGW 回归（configure + build 无编译警告、`ctest` 8/8）。以上依赖与选项结论来自源码与 CMake 文件的静态核对，**未经过 MSVC 实际编译**。
- 建议验证步骤：`cmake -S . -B build\vs2022 -G "Visual Studio 17 2022" -A x64` → `cmake --build build\vs2022 --config Release` → `ctest --test-dir build\vs2022 -C Release`；或用 VS2022“打开文件夹”后直接构建 `portfwd`。产物位于 `build\vs2022\bin\Release\`。

### 8.12 连接后远程命令交互（2026-11-09）

控制台底部新增命令行：一个单行输入框 + “运行”按钮，回车或点击按钮提交一条远程命令，stdout 逐行写入日志区，失败与退出码也写日志。

- 复用链路：`ui_cmd_submit()` → `pf_app_exec()`（app.h）→ 应用层队列 `APP_CMD_EXEC` → 控制线程 `handle_exec()` → `pf_forward_exec()`；回调 `exec_output_cb` 按行拆分 stdout（上限 4 KiB），结束时写 `命令完成，退出码 N`，通道失败写 `远程命令执行失败：会话中断或通道错误`。
- 前置校验：未连接时 UI 层直接写 `尚未连接，远程命令未执行`，不进入队列；空命令直接忽略；队列满写 `命令队列已满，请稍后重试`。
- 焦点与编辑：命令行使用独立焦点通道 `g_cmd_focus` / `g_cmd_caret`（与左侧表单的 `g_focus` 互斥），支持退格、Delete、左右、Home/End，最多 255 字符；点击其他区域、`Esc`、`Tab` 均退出焦点；`WM_SETCURSOR` 在输入框上给 IBEAM。
- 布局：`console_h` 的 clamp 由 160/220 px 提升为 180/240 px，控制台底部切出 34 px 的命令行区（`g_layout.console_cmd`），日志正文区改为 `console_body`；命令行在空日志早退之前绘制，保证无日志时也可见。
- 验证：`cmake --build build/app` 通过；`ctest` 8/8 通过；实机（mock sshd 回环、密码认证）输入 `mock-short` 后日志依次为 `执行远程命令：mock-short`、`ok`、`命令完成，退出码 7`，全程无“尚未连接”告警，cfg.ini 验证后已还原。
- 偏差：未在真实服务器上验证（当前无可用测试机），交互结论仅来自 mock sshd。
- 后续调整：命令行与结果显示已迁入“终端”标签，本节描述的控制台底部命令行不再存在，见 8.13。

### 8.13 终端标签（2026-11-09）

规则卡片在“端口转发”“SOCKS5”之后新增第三个标签“终端”，把 8.12 的控制台命令行迁移过来：命令输入与执行结果都留在终端标签内，控制台只保留日志。

- 标签：`g_rule_tab` 取值 0/1/2；终端页不显示“新建规则”按钮，规则行遍历（`rule_filtered_count()/rule_filtered_index()`）在 `g_rule_tab == 2` 时返回 0/-1。
- 布局：`draw_terminal()` 占据 `rules_body`（内缩 13 px），底部预留 34 px 输入行（输入框 + “运行”按钮，`HIT_TERM_CMD` / `HIT_TERM_RUN`），正文行高 18 px；`rules_foot` 显示提示语与“共 N 行”。
- 输出通道：不再复用日志字符串，改用独立环形缓冲 `g_term[500]` + 窗口消息 `PF_WM_APP_TERM`（`WM_APP + 3`，app.h 定义 `pf_term_kind` = OUT/CMD/STATUS）。控制线程 `term_post()` 把命令回显、stdout 每行、退出码/失败状态分别投递到 UI（`term_append()` 复制入环、淘汰最旧、并 `InvalidateRect(&g_layout.rules)`），GUI 线程负责释放文本。
- 与日志的关系：`pf_log_write` 的文件审计与日志区保持原样（`执行远程命令：…`、`ok`、`命令完成，退出码 7` 仍写日志），终端只是并行的一条显示通道。
- 上限：每个字符串 `dup_wide` 复制，长度不额外截断；环形 500 行，超出淘汰最旧，避免无界增长。
- 验证：`cmake --build build/app` 通过；`ctest` 8/8 通过（`forward` 首轮曾因环境时序偶发失败，单独重跑与整体重跑均通过）；实机（mock sshd 回环、密码认证）切到“终端”输入 `mock-short` 后，终端依次显示 `$ mock-short`、`ok`、`命令完成，退出码 7`，底部显示“共 3 行”，控制台卡片已无命令行。
- 修复记录：初版用 `swprintf(L"$ %s")`，MinGW 宽字符 printf 下 `%s` 按窄串解释，命令回显只显示首字母；改为 `_snwprintf(…, L"$ %ls", …)`（与项目其余 `_snwprintf` 用法一致）。另外行数文本所在页脚未被刷新（新行只失效 `rules_body`），改为失效整个 `rules`。
- 偏差：未在真实服务器上验证（当前无可用测试机），结论仅来自 mock sshd。

### 8.14 终端命令历史与 mock 的 ls 模拟（2026-11-09）

保持一次性 exec 不变（每次回车仍是一条独立远程命令），只增强终端输入体验；同时给 mock sshd 补一条 `ls` 的固定输出，便于界面验收多行 stdout。

- 历史：`PF_UI_CMD_HISTORY = 50` 的环形数组 + 总计数 `g_cmd_history_total`；提交时入栈，连续重复命令只保留一条；`VK_UP` / `VK_DOWN` 从最新一条向前/向后翻，翻到最新一条之后再按 `VK_DOWN` 恢复首次翻历史前正在输入的内容（`g_cmd_draft`）。编辑（`WM_CHAR`、退格、删除）会把翻历史游标复位。
- 落点：`ui_cmd_history_key()` / `ui_cmd_recall()` / `ui_cmd_push_history()`，`WM_KEYDOWN` 中仅当 `g_cmd_focus` 时处理上下键，不影响左侧表单字段。
- 文案：输入框占位改为“输入远程命令，回车执行（上下键翻历史）”。
- mock：`tests/mock_sshd.c` 对以 `ls` 开头（`ls` / `ls -l` 等）的命令返回固定五行目录列表与退出码 0，仅用于界面验收，不改变产品行为。
- 验证：`cmake --build build/app` 无警告；`ctest` 8/8 通过；实机（mock sshd 回环、密码认证）在“终端”标签输入 `ls` 回车后，终端依次显示 `$ ls`、五行文件列表、`命令完成，退出码 0`，页脚“共 7 行”，输入框自动清空；截图见 `build/tmp/shot_ls.png`。
- 边界（一次性 exec 固有）：每条命令是新的 session，`cd` 不保留（需写成 `cd A && ls`）；stdout 上限 4 KiB、20 s 超时；只读 stdout，stderr 丢弃，不支持 stdin 与全屏交互程序。
- 偏差：mock 演示的输出不是真实服务器数据；真实服务器已单独验证 `pwd` / `ls -la` / `ls /`（见下），但未验证复杂命令、大输出与断线场景。

**真实服务器验证（2026-11-09）**

- 目标：`frp.xuexi.cc.cd:50188`、`root`、密码认证；密码以 DPAPI 密文保存到 `build/app/bin/cfg.ini`（`SSHPassEnc`）。
- 结果：终端依次执行 `ls`（无输出，退出码 0——`ls -la` 显示 `/root` 只有点文件，证实空目录本就无输出）、`pwd`（`/root`）、`ls -la`（`total 8` 及点文件）、`ls /`（32 行真实目录），全部退出码 0；会话详情显示 `password` / `chacha20-poly1305@openssh.com`；`ls /` 超出可视行数后右侧出现滚动条；终端全程无“命令完成，退出码”行（该行仅留在会话日志）。截图 `build/tmp/real_cmds.png`。

**同日调整（2026-11-09 晚）**

- 去掉退出码状态行：`exec_output_cb()` 不再向终端投递“命令完成，退出码 N”，只保留 `pf_log_write` 文件审计；`PF_TERM_STATUS` 仍用于“尚未连接”“命令未被接受”“会话中断或通道错误”等失败提示。
- 终端滚动：`g_term_scroll` 记录距最新行的行数（0 = 贴底），`g_term_visible` 在 `draw_terminal()` 中按输出区高度与行高计算；绘制起点 `start = count - visible - scroll`，仅在 `max_scroll > 0` 时于右侧绘 3 px 轨道与滑块（沿用规则列表样式：`line` / `line_hover`，滑块不小于 22 px）。
- 滚轮：`WM_MOUSEWHEEL` 在终端页（`g_rule_tab == 2`）按每格 3 行滚动并在两端钳制；提交命令后 `g_term_scroll = 0` 回到底部。
- 修复记录：首版滚轮用了 `g_term_scroll -= delta * 3`，Windows 正 delta（向前滚）会被立刻钳制到 0，表现为滚轮无反应；改为 `+=`。
- 验证：`cmake --build build/app` 无警告；`ctest` 8/8 通过；mock 回环下连续 3 次 `ls`（18 行）页脚显示“共 18 行”，右侧滚动条出现，滚轮上滚后滑块由底部移到顶部、视图回到最早一条命令；终端不再出现“命令完成，退出码”。截图 `build/tmp/shot_ls.png`（贴底）与 `build/tmp/shot_scroll.png`（上滚后）。
- 会话日志不再记录远程命令的 stdout（2026-11-09）：`exec_output_cb()` 只把输出投递给终端；同日又去掉命令本身，`handle_exec()` 不再写“执行远程命令：xxx”（离线提示也不再带命令文本），日志只剩“命令完成，退出码 N”审计行。真实服务器（`frp.xuexi.cc.cd:50188`）复验：终端显示 `pwd`、`ls -la`、`ls /`（32 行）真实输出，会话日志仅 3 行“命令完成，退出码 0”，无命令记录与输出行；截图 `build/tmp/real_cmds.png`。

## 9. 已知风险

1. ~~**加密后端 + libssh 在 MinGW 下的静态链接**~~：M0 已通过（mbedTLS 需开启 `MBEDTLS_THREADING_C` / `MBEDTLS_THREADING_PTHREAD`，否则 libssh `auto_init` 失败）。
2. **libssh 的 `ssh_channel_listen_forward` 在 Windows 上的实际行为**：M3 已用 mock sshd 在回环验证（固定与临时端口、取消、重绑）；真实服务器仍未验证。
3. **无测试服务器**：`38.14.212.62:10532` 当前不可达，密钥不存在。M2 起用 `mock_sshd` 自包含测试；真实环境验证延后，交付时必须如实标注。
4. **单会话拓扑**：会话断开将同时影响所有规则，需要清晰的重连与状态上报。