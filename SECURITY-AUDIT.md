# 安全审计报告 — SSH 端口转发系统（portfwd v2.0.0）

- 日期：2026-11-11
- 方式：纯静态源码审查（逐文件人工通读 + 定向 grep），**未执行目标代码**，未访问任何真实服务器
- 范围：`src/`（全部）、`tests/`、`tools/`、`cmake/`、`res/`、根配置；`third_party/` 仅核对版本与接入点
- 基线验证：`ctest --test-dir build/app` 12/12 通过（2026-11-11，MinGW Release，实测 11.2s）
- 审计运行目录（回滚与哈希基线）：`%TEMP%\portfwd-audit-20261111\`（`baseline-sha256.txt` 73 个文件哈希；`rollback/` 存有 11 个核心文件修改前副本；`portfwd-before.exe` 为构建产物留档）

## 1. 总体结论

代码库安全态势**良好**：线程所有权模型清晰且被严格遵守；凭据生命周期（DPAPI + SecureZeroMemory）
处理完整；TOFU 实现正确且无绕过入口；SOCKS5 解析器为逐字节精确读取，未发现越界或请求走私；
日志约定无密码/密钥泄漏。本次审查**未发现需要立即修改代码的已确认漏洞**，
所有疑点经复核后均不成立或列为“待部署确认”。唯一的代码级修正项是 `res/portfwd.rc`
中被注释的 manifest 引用（见 2.1，属配置问题而非代码缺陷）。

## 2. 发现清单

### 2.1 已确认问题（建议修复）

| # | 级别 | 位置 | 问题 | 影响 | 修复建议 |
|---|---|---|---|---|---|
| F-1 | 中 | `res/portfwd.rc:1` | 行首为 `// 1 24 "portfwd.manifest"`，manifest 未嵌入 exe（已验证：`build/app/bin/portfwd.exe` 内只存在 MinGW 链接器默认的 longPathAware 清单，无 PerMonitorV2/声明清单）。 | PerMonitorV2 失效：非主显示器高 DPI 缩放下模糊/布局错位；Common-Controls v6 依赖缺失时界面回退旧主题。与 `DESIGN.md` §8.9“manifest 可检出 PerMonitorV2”的验收记录不符，说明该行在此之后被改动过。 | 去掉行首 `// ` 使其成为 `1 24 "portfwd.manifest"`，重新构建。若为规避 MinGW ld "multiple manifests" 警告而有意为之，请在 DESIGN.md 记录该决策并接受 DPI 后果。 |
| F-2 | 低 | `tools/build_deps.sh:63-67` | 三方源码下载仅校验大小（`-lt 10000`），无 SHA256 校验；`third_party/src` 中现有压缩包哈希已留档。 | 供应链：镜像/CDN 篡改可注入后门并进入最终静态链接产物。 | 在脚本中加入 `sha256sum -c`，或在 README 固化各包官方哈希（本次审计已留存现值）。 |
| F-3 | 低 | `src/log.c:171-172` | 每条日志无条件 `OutputDebugStringA`；本机 `build/app/bin/portfwd.log` 已含主机名/端口等运行信息。 | 同机低权限进程可用 DebugView 读取全部会话日志（信息泄露面扩大，无密码故低危）。 | 加编译开关（如 Release 下 `#if defined(PF_LOG_DEBUG_OUTPUT)`）或运行时开关。 |
| F-4 | 信息 | `DESIGN.md:194,199,325`、`tests/*`、`tools/mock_run.c:18` | 文档含真实服务器地址 `frp.xuexi.cc.cd:50188`、`38.14.212.62:10532` 与测试口令 `s3cret`（仅 mock）。 | 仓库若公开会暴露内部基础设施地址；测试口令无实际风险。 | 文档中改为占位符；`s3cret` 为 mock 专用可保留。 |

### 2.2 复核后不成立（记录以避免重复报告）

| 疑点 | 结论与依据 |
|---|---|
| `forward.c` 初始 `revoke/stats_epoch` 为 0，`slot_attach` 捕获 0，`session_tick` 比较相等 → 通道存活，无撤销风暴 | 源码走读确认：calloc 后计数为 0，attach 捕获 0，首次比较相等，行为正确。（审计中曾提出“置 1”的改动，已回退，`src/forward.c` 哈希与基线一致。） |
| `forward.c:315-362 socks_complete` 成功路径未置 `c->result=1`，SOCKS 线程重发失败码 → 流破坏 | 不成立：IOCP attach 成功路径 `InterlockedExchange(&c->result, 1)`（`:340`）后 return；`pending` 套接字不被 select，SOCKS 线程只看 result；失败才回码 5。 |
| SOCKS 重建时 SSH 线程向已 free 的 token 写结果（UAF） | 不成立：`socks_listener_stop` 先 join SOCKS 线程、`pf_ssh_cancel_direct` 等待所有在途请求投递完成，`socks_conns_free` 之后才释放（`forward.c:999-1019`）。 |
| `session_loop` 读 `s->forward_count` 无锁（`ssh_client.c:707`） | 可接受：该字段仅会话线程写（`:721`），控制线程不写该副本；`pf_ssh_set_forwards` 只写 `pending_*`。 |
| `pf_ssh_get_info` 读 `connected_at`、`ui_poll` 快照拼接 | 均在 `s->lock`/`g_lock` 内，无撕裂风险。 |
| known_hosts 路径含非 ASCII 时 `pf_wide_to_acp_dup` 降级（`ssh_client.c:454`） | 依赖 libssh ANSI fopen；中文用户名 Windows（ACP=GBK）可写。列为待部署确认 R-2，非缺陷。 |
| 终端 OSC 52（剪贴板） | libvterm 仅在设置 selection 回调时处理（`state.c:1823-1827`）；本项目未注册 selection 回调，无剪贴板外泄路径。 |

### 2.3 待部署确认（needs_validation，不计严重级别）

| # | 位置 | 缺失事实 | 验证方法 |
|---|---|---|---|
| R-1 | SOCKS5/远程转发对任意目标的可达性 | SOCKS5 CONNECT 接受任意 host:port（`forward.c:296` 直接 open forward），绑定 127.0.0.1 时仅本机用户可用——属产品功能而非漏洞；但若用户改 `SocksBind=0.0.0.0`，即成为**无认证开放代理**（仅 WARN 日志，`forward.c:815`）。 | 部署审查：确认发布配置不含非回环 SocksBind；若需开放给局域网，应在 UI 强制二次确认+可选白名单。 |
| R-2 | `%USERPROFILE%\.ssh\known_hosts` 非 ASCII 路径 | libssh 0.11.3 在 Windows 的 fopen 语义未在源码内可见。 | 用中文用户名账户实测一次 TOFU 写入（`ssh_test_gui.exe` 即可复现）。 |
| R-3 | MSVC 分支 | 本机无 VS2022/Windows SDK，`cmake/third_party_msvc.cmake` 未编译验证（与 DESIGN.md §8.11 结论一致）。 | 按 DESIGN.md §8.11 建议步骤在 VS2022 环境构建+ctest。 |

## 3. 已检查且安全的关键点（覆盖声明）

1. **认证与主机密钥**（`ssh_client.c:425-526`）：CHANGED/OTHER 拒绝且断开；UNKNOWN/NOT_FOUND 写入后继续；ERROR 拒绝；认证失败为 fatal 不重试（`:783-786`）；无任何“忽略密钥”路径。
2. **凭据内存安全**（`config.c`/`app.c`/`ui_main.c`）：密码释放前一律 SecureZeroMemory（config.c:288/714、app.c:142/180/223、ssh_client.c:1481/1521、exec 命令串 ssh_client.c:1162）；日志写入口径核查无密码/通道内容。
3. **SOCKS5 解析**（`forward.c:170-310`）：缓冲 271 字节覆盖 255 方法/255 域名+2 端口上限；域名逐字符校验可打印 ASCII；port=0/ATYP 非法/非 no-auth 均拒绝；分片读取不吞后续载荷。
4. **relay SPSC 队列**（`relay.c`）：单生产者/单消费者索引、reserve/commit 与 peek/consume 各自配对；`assert` 防御 reserved/exposed 重叠；回绕用无符号减法。
5. **UI 消息所有权**（`app.c:56-70/115-126/638-654`、`ui_main.c:5117-5128/4962-4975`）：PostMessage 失败即本地释放，成功由 GUI free；关闭时先停 sink 再排空队列（`ui_main.c:4762-4771`），无泄漏/双释放。
6. **INI 与文件写入**：读取限 1MiB（config.c:13）；原子写 tmp+MoveFileEx+WriteThrough（config.c:690）；SFTP 下载走 `*.tmp`+CREATE_NEW+MoveFileEx REPLACE（sftp_client.c:86-91/123），上传新文件 O_EXCL 防未确认覆盖（:78）。
7. **注入面**：无 `system/popen/ShellExecute/CreateProcess`（全 src grep 仅命中注册表写入 `ui_tray.c:174`，路径带引号 `:172`，无未加引号路径问题）；UI 端口输入仅允许数字（ui_main.c:925）。

## 4. 性能与结构观察（非安全发现）

1. `draw_console` 每次重绘遍历全部 2000 行做过滤（`ui_main.c:4546-4551`）→ 可在 `log_append` 时增量维护过滤桶；当前量级（2000×wcsstr）实测无感知，列为低优先。
2. `ui_main.c` 已达 5187 行，规则表/终端/设置浮层可拆为独立翻译单元，降低单文件耦合（纯结构建议）。
3. `pf_ui_sftp_poll` 100ms 全量快照拷贝（`pf_sftp_snapshot` 约 8MB 含 2048×1024B 条目）→ 内存带宽可感知；建议快照内仅存目录页所需字段或改事件驱动。
4. exec 输出 4KiB 上限 + 20s 超时、direct open 32 并发、每连接 relay 4×64KiB —— 上限设置合理，防资源耗尽。
5. `third_party/src` 中 341MB 未引用压缩包（openssl、strawberry-perl、2 个 perl 模块）不影响运行，但显著增大工作区；删除属文件清理决策，见 §5。

## 5. 冗余文件清单（核查结论：**本次一律不删除**，仅供决策）

| 路径 | 类型 | 体积 | 依据 |
|---|---|---|---|
| `third_party/src/openssl-3.5.9.tar.gz` | 未引用 | 51 MB | 构建只用 mbedTLS（CMakeLists、build_deps.sh、third_party_msvc.cmake 均无 openssl 引用） |
| `third_party/src/strawberry-perl-portable.zip` | 未引用 | 290 MB | 无任何脚本引用；仅为历史构建 openssl 时遗留 |
| `third_party/src/Locale-Maketext-Simple-0.21.tar.gz`、`Params-Check-0.38.tar.gz` | 未引用 | 21 KB | 同上（perl 模块） |
| `third_party/src/mbedtls-3.6.7.tar.bz2` | 重复 | 5.2 MB | `.tar.gz` 同版本已被 CMake 使用；`build_deps.sh:66` 用 bz2，故二选一保留并统一 |
| `build/` 整体（含 deps/tools 两份 strawberry-perl 解包） | 生成产物 | ≈3.3 GB | 可随时由 cmake+build_deps.sh 重建；清理可回收 99% 空间，但不属于源码 |
| `ui/*.py`、`ui/sftp-preview.check.js`、`ui/sftp-preview.template.html` | 一次性脚本 | 46 KB | 仅服务 SFTP 界面开发期；原型已落地到 src/ui，可归档 |
| `tests/sftp_ui_preview.c`、`tools/probe_ssh.c` | 保留 | — | sftp_ui_preview 是隔离预览工具、probe_ssh 是 M0 验收工具；均无害且被 CMakeLists 引用 |

> 处置原则（与目标一致）：删除前需逐项人工确认；建议仅对 `build/` 与 `third_party/src` 未引用包操作，且在确认“重建能力可用”后再执行。

## 6. 验证与回滚

- 已执行验证：`ctest --test-dir build/app` 12/12 通过（输出见会话记录；无源码改动，属基线复测）。
- 未执行：真实服务器连接（需用户提供可达主机与凭据）、MSVC 构建（环境缺失）、
  F-1 修复后的 DPI 实测（涉及重新构建 exe，属代码变更，未在本轮实施）。
- 回滚：本轮未修改任何源码（`src/forward.c` 等哈希与基线一致，已验证）。
  新增文件仅 `README.md` 与 `SECURITY-AUDIT.md`，删除即完全还原。
  若实施 F-1：备份 `res/portfwd.rc` 后删除行首 `//`，重新构建；`%TEMP%\portfwd-audit-20261111\rollback\` 无此文件，可从本报告 §2.1 记录还原该行。
