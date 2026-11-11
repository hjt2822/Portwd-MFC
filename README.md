# SSH 端口转发系统（portfwd v2.0.0）

原生 Windows SSH 端口转发客户端：一条 libssh 会话承载全部转发规则，IOCP 承担数据面，
Win32 纯 C 界面，含 SOCKS5 代理、远程终端、SFTP 文件管理。单 exe、无第三方运行库 DLL。

- 设计文档（架构、里程碑、验收记录）：`DESIGN.md`
- UI 设计计划：`ui/WIN32_UI_PLAN.md`
- 安全审计报告：`SECURITY-AUDIT.md`（2026-11-11 审查结论与待确认项）

## 构建与运行

```sh
# MinGW（本机已验证的配置）
cmake -S . -B build/app -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/app
ctest --test-dir build/app          # 12 项测试

# MSVC / VS2022（脚本就绪，本机未验证，见 DESIGN.md §8.11）
cmake -S . -B build/vs2022 -G "Visual Studio 17 2022" -A x64
```

产物在 `build/app/bin/portfwd.exe`。首次运行在 exe 同目录生成 `cfg.ini` 与 `portfwd.log`。
第三方依赖（libssh 0.11.3 / mbedTLS 3.6.7 / zlib 1.3.1 / libvterm 0.3.3）已 vendored：
MinGW 用 `third_party/{libssh,mbedtls,zlib}` 预编译库；MSVC 由 `cmake/third_party_msvc.cmake`
从 `third_party/src/*.tar.*` 源码重建。依赖构建脚本：`tools/build_deps.sh`。

## 配置（cfg.ini，`[frmMain]`）

| 键 | 说明 |
|---|---|
| `ConfigVersion` | 2 = 当前格式；缺失时按旧版 RC4 迁移为 DPAPI |
| `SSHIp/SSHPort/SSHUser` | 服务器地址、端口（默认 22）、用户（默认 root） |
| `SSHPassEnc` | DPAPI 加密密码（entropy `PortForwardNative/v2`），明文密码不落盘 |
| `SSHPriKey` / `AuthMode` | 私钥路径；`key` 或 `password` |
| `SocksBind` | SOCKS5 监听地址，默认 `127.0.0.1`（非回环会记 WARN 日志） |
| `RemotePortN` / `LocalPortN` | 规则 N；`RemotePortN=` 为空表示该行是 SOCKS5 规则 |
| `StartMinimized/AutoStart/AutoReconnect/Theme` | 界面行为（自启写 `HKCU\...\Run`） |
| `TerminalFont/TerminalFontPx/TerminalHighlight/TerminalScheme` | 终端外观 |

主机密钥采用 TOFU：首次连接写入 `%USERPROFILE%\.ssh\known_hosts`，密钥变更即拒绝，无“忽略”入口。

## 目录与逐文件说明

### 根目录

| 文件 | 作用 |
|---|---|
| `CMakeLists.txt` | 构建定义：pf_core 静态库、portfwd GUI、全部测试与手工工具；MinGW/MSVC 双分支 |
| `DESIGN.md` | 架构决策、线程所有权规则、里程碑与历次验收记录（最完整的项目文档） |
| `cfg.ini` | 用户配置样例/实际配置（DPAPI 密文与本机用户绑定，换机不可解） |
| `README.md` | 本文件 |

### src/ — 核心与数据面

| 文件 | 作用 |
|---|---|
| `main.c` | WinMain：单实例互斥体、窗口注册、消息循环 |
| `app.c/.h` | 应用层：16 槽命令队列（GUI→控制线程）、100ms 快照发布、规则增删撤销/启停、终端与 SFTP 会话编排、密码视图 |
| `config.c/.h` | cfg.ini 读写：BOM/UTF-16/ANSI 解码、原子写（tmp+MoveFileEx）、旧版 RC4→DPAPI 迁移、规则表 |
| `legacy_rc4.c/.h` | 旧版 Delphi uRC4.pas 的逐字节复刻（仅一次性迁移用；密钥常量在此，属混淆非加密） |
| `pf_dpapi.c/.h` | CryptProtectData/UnprotectData 封装 + 自实现 Base64 + `pf_secure_zero` |
| `ssh_client.c/.h` | libssh 会话线程：TOFU known_hosts、密码/公钥/键盘交互认证、指数退避重连、远程转发绑定状态机、exec（4KiB/20s 上限）、持久 shell（PTY、10 分钟空闲超时）、direct-tcpip 队列（SOCKS 数据面） |
| `forward.c/.h` | 转发管理器：规则表（64 槽、唯一 SOCKS）、SOCKS5 监听线程（select，非阻塞、精确分片读取、10s 握手超时、48 并发）、forwarded-tcpip 通道接受、通道↔relay 绑定与撤销（revoke/epoch 计数） |
| `iocp.c/.h` | IOCP 引擎（单工作线程）：ConnectEx 回环拨号（10s 超时）、接管已连接 socket、WSARecv/WSASend、TCP_NODELAY，128 连接上限 |
| `relay.c/.h` | 每连接 SPSC 无锁环形队列（4×64KiB），引用计数、EOF/错误/唤醒原语 |
| `terminal.c/.h` | libvterm 封装：UTF-8、alt-screen、回滚缓冲（zlib 压缩行、16MiB 上限）、尺寸变更 |
| `terminal_highlight.c/.h` | 终端语法着色：ls -l 行解析（权限/日期校验）、ERROR/WARN 等关键词 |
| `sftp_client.c/.h` | 独立 SFTP 会话（run_service 独占）：目录列举（2048 项上限）、上传/下载（32KiB 块、临时文件+原子改名、覆盖确认）、取消 |
| `log.c/.h` | 线程安全文件日志：4MiB 启动轮转、四级过滤、UI sink 异步投递；约定不写密码/密钥/通道内容 |
| `util.c/.h` | UTF-8↔UTF-16/ACP 转换、文本读取（1MiB 上限）、exe 目录与路径拼接 |

### src/ui/ — Win32 界面

| 文件 | 作用 |
|---|---|
| `ui_main.c/.h` | 主窗口（约 5200 行）：布局、自绘控件命中、连接表单、规则页/终端页/SFTP 页、2000 行日志环形缓冲、1Hz 统计、设置浮层、规则弹窗/Toast/右键菜单 |
| `ui_theme.c/.h` | 三主题（林绿/海洋/云白）颜色 token、DPI 字体、GDI 绘制原语、DWM 标题栏联动 |
| `ui_controls.c/.h` | 按钮/分段/Tab/开关/徽标/输入框等自绘原语 |
| `ui_tray.c/.h` | 托盘图标与菜单、气泡、`TaskbarCreated` 重建、HKCU Run 自启写入 |
| `ui_sftp.c/.h` | SFTP 面板：原生 ListView + 自绘主题、路径栏、上传/下载对话框（下载必经另存为，不把远端名当本地路径） |

### tests/ — 测试（12 项 CTest + 手工工具）

| 文件 | 作用 |
|---|---|
| `mock_sshd.c/.h` | 自包含 libssh 服务端（回环）：密码认证、forwarded-tcpip、exec 模拟（含 ls 假输出） |
| `mock_sftp.inc` | SFTP 测试辅助片段 |
| `test_iocp.c` | ConnectEx 成功/拒绝、双向回显、慢消费者、半关闭、取消后计数归零（60s 超时） |
| `test_forward.c` | 转发注册/重绑/统计/在线规则应用/回滚、SOCKS5 全流程（120s 超时） |
| `test_ssh_client.c` | 密码/公钥认证、错误密码即 FATAL、TOFU 与主机密钥变更、keepalive、exec/取消 |
| `test_app_terminal.c` | app 层终端链路（独立会话、代际校验、错误密码路径） |
| `test_sftp.c` | 上传覆盖确认、取消、目录读取 |
| `test_config.c` | INI 解析、旧 RC4 迁移、DPAPI 往返、跨机密文拒绝、Unicode 密码 |
| `test_dpapi.c` `test_legacy_rc4.c` `test_util.c` `test_log.c` | 对应单元测试 |
| `test_terminal.c` `test_terminal_highlight.c` | 终端回滚/尺寸/着色 |
| `probe_ssh.c` | M0 探针：ed25519 加载与会话配置（注册为可执行，非 CTest） |
| `sftp_ui_preview.c` | SFTP UI 截图预览工具（自带 stub，不连网），未注册 CTest |

### tools/ — 手工验收与依赖构建

| 文件 | 作用 |
|---|---|
| `build_deps.sh` | 从官方源码构建 zlib/mbedTLS/libssh 静态库（MinGW；固定版本号，无哈希校验） |
| `real_check.c` | 真实服务器命令行验收：凭据只从 `PF_TEST_*` 环境变量读取，不落盘 |
| `ssh_test_gui.c/.rc/.manifest` | 真实服务器 GUI 验收工具（密码只在编辑框与零化副本中） |
| `inspect_config.c` | cfg.ini 解析诊断（不打印密码本身） |
| `mock_run.c` | 启动 mock sshd 供 GUI 手工验收（内置测试口令 s3cret，仅回环） |

### ui/ — 设计原型与一次性脚本

| 文件 | 作用 |
|---|---|
| `prototype.html` | UI 视觉原型（HTML/JS，非产品代码） |
| `WIN32_UI_PLAN.md` | P0–P7 界面实施计划与验收口径 |
| `sftp-preview.template.html`、`build_sftp_design.py`、`implement_sftp_a.py`、`run_sftp_build.py`、`sftp-preview.check.js` | SFTP 界面开发期的一次性生成/校验脚本（设计系统输出到 `design-system-sftp/`；改完界面后可归档） |

### res/ 与 cmake/

| 文件 | 作用 |
|---|---|
| `res/portfwd.rc` | 图标 + 版本资源；注意 manifest 引用行当前被注释（见审计报告） |
| `res/portfwd.manifest` | PerMonitorV2 DPI + Win10/11 声明（当前未嵌入 exe） |
| `res/portfwd.ico` | 应用图标（16–256 多尺寸） |
| `cmake/third_party_msvc.cmake` | MSVC 下从源码重建三方库并接线（CMP0091、CMake4 兼容、mbedTLS 线程后端） |
| `cmake/mbedtls_msvc_config.h` | mbedTLS 用户配置：`MBEDTLS_THREADING_ALT`（libssh winlocks 必需） |

### 其他目录

- `third_party/`：预编译库（libssh/mbedtls/zlib 的 include+lib）+ `src/` 官方源码包 + `libvterm/` 源码。
  其中 `src/openssl-3.5.9.tar.gz`（51MB）、`src/strawberry-perl-portable.zip`（290MB）及两个 perl 模块包**不被任何构建脚本引用**，属清理候选（见审计报告，未经确认不删除）。
- `build/`：全部为生成产物（含依赖解包副本与截图），可整体重建；`build/deps` 与 `build/tools` 下各有一份 strawberry-perl 解包（共约 2.2GB）。
- `design-system-sftp/`：`ui/build_sftp_design.py` 生成的设计 token 文档。

## 维护要点

1. **线程所有权不可违反**（DESIGN.md §4）：libssh 只在会话线程；socket 只在 IOCP 线程；GUI 只收 `WM_APP_*`。
2. 修改 `forward.c` 规则逻辑时保持 revoke/epoch 语义：通道持有捕获值，`slot_reset` 递增计数使旧通道失效。
3. 密码仅存于：DPAPI 密文（cfg.ini）、`g_config.password`、`g_password_view`、UI 编辑框；释放前必须 `SecureZeroMemory`。
4. 新增日志行不得包含密码、私钥、通道内容；错误文案映射见 `ui_main.c` `detail` 解析。
5. 回滚基线：源码 SHA256 清单与修改前二进制副本保存于审计运行目录（`SECURITY-AUDIT.md` 附路径）。
