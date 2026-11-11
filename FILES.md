# 文件作用清单

本清单逐项覆盖生成时的 302 个 Git 跟踪文件。只读取路径与文件元数据，不包含配置、密文、密钥或个人连接信息。第三方文件标记其在依赖包中的角色，不代表逐个完成安全审计。

构建目录、Git内部文件和本地审查产物不属于源码清单；它们的用途见 README。新增项目文档另列于文末。

| 文件 | 作用 |
|---|---|
| [.gitignore](.gitignore) | 版本控制忽略规则，排除构建目录与本地审查产物 |
| [CMakeLists.txt](CMakeLists.txt) | 项目构建入口，定义核心库、Win32 GUI、测试与验收工具 |
| [DESIGN.md](DESIGN.md) | 项目架构、线程所有权、设计决策与历史验收记录 |
| [README.md](README.md) | 项目使用、配置、目录导航和维护说明 |
| [SECURITY-AUDIT.md](SECURITY-AUDIT.md) | 历史安全审查记录；本轮状态以审查目录与优化记录为准 |
| [cfg.ini](cfg.ini) | 已跟踪的本机配置文件；可能包含用户绑定密文和连接信息，不应当作可公开样例 |
| [cmake/mbedtls_msvc_config.h](cmake/mbedtls_msvc_config.h) | MSVC 下 mbedTLS 线程后端配置 |
| [cmake/third_party_msvc.cmake](cmake/third_party_msvc.cmake) | MSVC 静态依赖的源码解包、构建和链接接入 |
| [res/portfwd.ico](res/portfwd.ico) | Windows 应用图标资源 |
| [res/portfwd.manifest](res/portfwd.manifest) | Common-Controls v6、DPI 感知与 Windows 兼容声明 |
| [res/portfwd.rc](res/portfwd.rc) | 应用图标、版本和 manifest 的资源编译入口 |
| [src/app.c](src/app.c) | 应用命令队列、快照发布及转发/终端/SFTP会话编排的实现 |
| [src/app.h](src/app.h) | 应用命令队列、快照发布及转发/终端/SFTP会话编排的声明及调用约定 |
| [src/config.c](src/config.c) | INI配置解析、DPAPI持久化与旧格式迁移的实现 |
| [src/config.h](src/config.h) | INI配置解析、DPAPI持久化与旧格式迁移的声明及调用约定 |
| [src/forward.c](src/forward.c) | 远程转发规则、SOCKS5握手、通道绑定与撤销的实现 |
| [src/forward.h](src/forward.h) | 远程转发规则、SOCKS5握手、通道绑定与撤销的声明及调用约定 |
| [src/iocp.c](src/iocp.c) | Windows IOCP套接字连接、收发与连接生命周期的实现 |
| [src/iocp.h](src/iocp.h) | Windows IOCP套接字连接、收发与连接生命周期的声明及调用约定 |
| [src/legacy_rc4.c](src/legacy_rc4.c) | 旧配置RC4兼容解码，仅供迁移的实现 |
| [src/legacy_rc4.h](src/legacy_rc4.h) | 旧配置RC4兼容解码，仅供迁移的声明及调用约定 |
| [src/log.c](src/log.c) | 日志级别、文件输出、轮转与界面日志回调的实现 |
| [src/log.h](src/log.h) | 日志级别、文件输出、轮转与界面日志回调的声明及调用约定 |
| [src/main.c](src/main.c) | WinMain入口、单实例控制、窗口与消息循环 |
| [src/pf_dpapi.c](src/pf_dpapi.c) | 用户范围DPAPI加解密、Base64及敏感内存清零的实现 |
| [src/pf_dpapi.h](src/pf_dpapi.h) | 用户范围DPAPI加解密、Base64及敏感内存清零的声明及调用约定 |
| [src/relay.c](src/relay.c) | 双向SPSC环形缓冲、引用计数及流结束通知的实现 |
| [src/relay.h](src/relay.h) | 双向SPSC环形缓冲、引用计数及流结束通知的声明及调用约定 |
| [src/sftp_client.c](src/sftp_client.c) | 独立SFTP会话、目录、传输、取消、覆盖确认与快照的实现 |
| [src/sftp_client.h](src/sftp_client.h) | 独立SFTP会话、目录、传输、取消、覆盖确认与快照的声明及调用约定 |
| [src/ssh_client.c](src/ssh_client.c) | SSH认证、主机密钥、重连、转发、远程命令和PTY会话的实现 |
| [src/ssh_client.h](src/ssh_client.h) | SSH认证、主机密钥、重连、转发、远程命令和PTY会话的声明及调用约定 |
| [src/terminal.c](src/terminal.c) | libvterm封装、屏幕状态与压缩回滚历史的实现 |
| [src/terminal.h](src/terminal.h) | libvterm封装、屏幕状态与压缩回滚历史的声明及调用约定 |
| [src/terminal_highlight.c](src/terminal_highlight.c) | 终端文本规则解析与语法着色的实现 |
| [src/terminal_highlight.h](src/terminal_highlight.h) | 终端文本规则解析与语法着色的声明及调用约定 |
| [src/ui/ui_controls.c](src/ui/ui_controls.c) | Win32自绘控件绘制原语的实现 |
| [src/ui/ui_controls.h](src/ui/ui_controls.h) | Win32自绘控件绘制原语的声明及调用约定 |
| [src/ui/ui_main.c](src/ui/ui_main.c) | 主窗口布局、表单、规则页、终端、日志与消息处理的实现 |
| [src/ui/ui_main.h](src/ui/ui_main.h) | 主窗口布局、表单、规则页、终端、日志与消息处理的声明及调用约定 |
| [src/ui/ui_sftp.c](src/ui/ui_sftp.c) | SFTP列表面板、路径操作与本地文件选择的实现 |
| [src/ui/ui_sftp.h](src/ui/ui_sftp.h) | SFTP列表面板、路径操作与本地文件选择的声明及调用约定 |
| [src/ui/ui_theme.c](src/ui/ui_theme.c) | 主题颜色、DPI、字体与绘制辅助的实现 |
| [src/ui/ui_theme.h](src/ui/ui_theme.h) | 主题颜色、DPI、字体与绘制辅助的声明及调用约定 |
| [src/ui/ui_tray.c](src/ui/ui_tray.c) | 托盘菜单、通知与当前用户自启注册的实现 |
| [src/ui/ui_tray.h](src/ui/ui_tray.h) | 托盘菜单、通知与当前用户自启注册的声明及调用约定 |
| [src/util.c](src/util.c) | 编码转换、限长文本读取和Windows路径辅助的实现 |
| [src/util.h](src/util.h) | 编码转换、限长文本读取和Windows路径辅助的声明及调用约定 |
| [tests/mock_sftp.inc](tests/mock_sftp.inc) | 嵌入mock服务端的SFTP协议模拟实现 |
| [tests/mock_sshd.c](tests/mock_sshd.c) | 回环SSH服务端测试夹具，实现认证、转发、exec及SFTP模拟 |
| [tests/mock_sshd.h](tests/mock_sshd.h) | 回环SSH测试夹具启动停止接口 |
| [tests/probe_ssh.c](tests/probe_ssh.c) | 手工SSH密钥/会话能力探针，不属于CTest |
| [tests/sftp_ui_preview.c](tests/sftp_ui_preview.c) | 离线SFTP界面预览与控件状态验收，使用桩实现，不属于CTest |
| [tests/test_app_terminal.c](tests/test_app_terminal.c) | 应用层终端与SFTP会话编排的回归测试 |
| [tests/test_config.c](tests/test_config.c) | INI配置解析、DPAPI持久化与旧格式迁移的回归测试 |
| [tests/test_dpapi.c](tests/test_dpapi.c) | dpapi的回归测试 |
| [tests/test_forward.c](tests/test_forward.c) | 远程转发规则、SOCKS5握手、通道绑定与撤销的回归测试 |
| [tests/test_iocp.c](tests/test_iocp.c) | Windows IOCP套接字连接、收发与连接生命周期的回归测试 |
| [tests/test_legacy_rc4.c](tests/test_legacy_rc4.c) | 旧配置RC4兼容解码，仅供迁移的回归测试 |
| [tests/test_log.c](tests/test_log.c) | 日志级别、文件输出、轮转与界面日志回调的回归测试 |
| [tests/test_sftp.c](tests/test_sftp.c) | sftp的回归测试 |
| [tests/test_ssh_client.c](tests/test_ssh_client.c) | SSH认证、主机密钥、重连、转发、远程命令和PTY会话的回归测试 |
| [tests/test_terminal.c](tests/test_terminal.c) | libvterm封装、屏幕状态与压缩回滚历史的回归测试 |
| [tests/test_terminal_highlight.c](tests/test_terminal_highlight.c) | 终端文本规则解析与语法着色的回归测试 |
| [tests/test_util.c](tests/test_util.c) | 编码转换、限长文本读取和Windows路径辅助的回归测试 |
| [third_party/libssh/include/libssh/callbacks.h](third_party/libssh/include/libssh/callbacks.h) | 第三方 libssh 的 callbacks 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/libssh/include/libssh/legacy.h](third_party/libssh/include/libssh/legacy.h) | 第三方 libssh 的 legacy 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/libssh/include/libssh/libssh.h](third_party/libssh/include/libssh/libssh.h) | 第三方 libssh 的 libssh 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/libssh/include/libssh/libssh_version.h](third_party/libssh/include/libssh/libssh_version.h) | 第三方 libssh 的 libssh_version 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/libssh/include/libssh/libsshpp.hpp](third_party/libssh/include/libssh/libsshpp.hpp) | 第三方 libssh 的 libsshpp 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/libssh/include/libssh/server.h](third_party/libssh/include/libssh/server.h) | 第三方 libssh 的 server 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/libssh/include/libssh/sftp.h](third_party/libssh/include/libssh/sftp.h) | 第三方 libssh 的 sftp 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/libssh/include/libssh/sftpserver.h](third_party/libssh/include/libssh/sftpserver.h) | 第三方 libssh 的 sftpserver 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/libssh/include/libssh/ssh2.h](third_party/libssh/include/libssh/ssh2.h) | 第三方 libssh 的 ssh2 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/libssh/lib/cmake/libssh/libssh-config-release.cmake](third_party/libssh/lib/cmake/libssh/libssh-config-release.cmake) | 第三方已安装CMake包配置/目标导出（libssh-config-release.cmake） |
| [third_party/libssh/lib/cmake/libssh/libssh-config-version.cmake](third_party/libssh/lib/cmake/libssh/libssh-config-version.cmake) | 第三方已安装CMake包配置/目标导出（libssh-config-version.cmake） |
| [third_party/libssh/lib/cmake/libssh/libssh-config.cmake](third_party/libssh/lib/cmake/libssh/libssh-config.cmake) | 第三方已安装CMake包配置/目标导出（libssh-config.cmake） |
| [third_party/libssh/lib/libssh.a](third_party/libssh/lib/libssh.a) | 第三方链接库（libssh.a）；静态库或导入库属性按文件名区分，删除前需核对链接依赖 |
| [third_party/libssh/lib/pkgconfig/libssh.pc](third_party/libssh/lib/pkgconfig/libssh.pc) | 第三方pkg-config元数据或生成模板 |
| [third_party/libvterm/.bzrignore](third_party/libvterm/.bzrignore) | 上游Bazaar忽略规则 |
| [third_party/libvterm/.github/dependabot.yml](third_party/libvterm/.github/dependabot.yml) | 上游依赖更新配置 |
| [third_party/libvterm/.github/workflows/sync.yml](third_party/libvterm/.github/workflows/sync.yml) | 上游同步自动化定义 |
| [third_party/libvterm/CODE-MAP](third_party/libvterm/CODE-MAP) | 上游源码职责索引 |
| [third_party/libvterm/CONTRIBUTING](third_party/libvterm/CONTRIBUTING) | 上游贡献说明 |
| [third_party/libvterm/LICENSE](third_party/libvterm/LICENSE) | 上游MIT许可证，分发时须保留 |
| [third_party/libvterm/Makefile](third_party/libvterm/Makefile) | 上游独立构建规则 |
| [third_party/libvterm/README.md](third_party/libvterm/README.md) | 上游libvterm使用说明 |
| [third_party/libvterm/bin/unterm.c](third_party/libvterm/bin/unterm.c) | 上游终端转义序列处理命令行工具 |
| [third_party/libvterm/bin/vterm-ctrl.c](third_party/libvterm/bin/vterm-ctrl.c) | 上游终端控制命令行工具 |
| [third_party/libvterm/bin/vterm-dump.c](third_party/libvterm/bin/vterm-dump.c) | 上游终端状态转储工具 |
| [third_party/libvterm/doc/URLs](third_party/libvterm/doc/URLs) | 上游终端协议参考链接 |
| [third_party/libvterm/doc/seqs.txt](third_party/libvterm/doc/seqs.txt) | 上游终端控制序列说明 |
| [third_party/libvterm/find-wide-chars.pl](third_party/libvterm/find-wide-chars.pl) | 上游宽字符表生成辅助脚本 |
| [third_party/libvterm/include/vterm.h](third_party/libvterm/include/vterm.h) | 上游终端公共接口 |
| [third_party/libvterm/include/vterm_keycodes.h](third_party/libvterm/include/vterm_keycodes.h) | 上游终端按键码定义 |
| [third_party/libvterm/src/encoding.c](third_party/libvterm/src/encoding.c) | 上游libvterm encoding 模块的实现 |
| [third_party/libvterm/src/encoding/DECdrawing.inc](third_party/libvterm/src/encoding/DECdrawing.inc) | 上游终端字符编码/字符宽度数据表：DECdrawing.inc |
| [third_party/libvterm/src/encoding/DECdrawing.tbl](third_party/libvterm/src/encoding/DECdrawing.tbl) | 上游终端字符编码/字符宽度数据表：DECdrawing.tbl |
| [third_party/libvterm/src/encoding/uk.inc](third_party/libvterm/src/encoding/uk.inc) | 上游终端字符编码/字符宽度数据表：uk.inc |
| [third_party/libvterm/src/encoding/uk.tbl](third_party/libvterm/src/encoding/uk.tbl) | 上游终端字符编码/字符宽度数据表：uk.tbl |
| [third_party/libvterm/src/fullwidth.inc](third_party/libvterm/src/fullwidth.inc) | 上游终端字符编码/字符宽度数据表：fullwidth.inc |
| [third_party/libvterm/src/keyboard.c](third_party/libvterm/src/keyboard.c) | 上游libvterm keyboard 模块的实现 |
| [third_party/libvterm/src/mouse.c](third_party/libvterm/src/mouse.c) | 上游libvterm mouse 模块的实现 |
| [third_party/libvterm/src/parser.c](third_party/libvterm/src/parser.c) | 上游libvterm parser 模块的实现 |
| [third_party/libvterm/src/pen.c](third_party/libvterm/src/pen.c) | 上游libvterm pen 模块的实现 |
| [third_party/libvterm/src/rect.h](third_party/libvterm/src/rect.h) | 上游libvterm rect 模块的内部声明 |
| [third_party/libvterm/src/screen.c](third_party/libvterm/src/screen.c) | 上游libvterm screen 模块的实现 |
| [third_party/libvterm/src/state.c](third_party/libvterm/src/state.c) | 上游libvterm state 模块的实现 |
| [third_party/libvterm/src/unicode.c](third_party/libvterm/src/unicode.c) | 上游libvterm unicode 模块的实现 |
| [third_party/libvterm/src/utf8.h](third_party/libvterm/src/utf8.h) | 上游libvterm utf8 模块的内部声明 |
| [third_party/libvterm/src/vterm.c](third_party/libvterm/src/vterm.c) | 上游libvterm vterm 模块的实现 |
| [third_party/libvterm/src/vterm_internal.h](third_party/libvterm/src/vterm_internal.h) | 上游libvterm vterm_internal 模块的内部声明 |
| [third_party/libvterm/t/02parser.test](third_party/libvterm/t/02parser.test) | 上游libvterm回归夹具：02parser；不属于项目CTest集合 |
| [third_party/libvterm/t/03encoding_utf8.test](third_party/libvterm/t/03encoding_utf8.test) | 上游libvterm回归夹具：03encoding_utf8；不属于项目CTest集合 |
| [third_party/libvterm/t/10state_putglyph.test](third_party/libvterm/t/10state_putglyph.test) | 上游libvterm回归夹具：10state_putglyph；不属于项目CTest集合 |
| [third_party/libvterm/t/11state_movecursor.test](third_party/libvterm/t/11state_movecursor.test) | 上游libvterm回归夹具：11state_movecursor；不属于项目CTest集合 |
| [third_party/libvterm/t/12state_scroll.test](third_party/libvterm/t/12state_scroll.test) | 上游libvterm回归夹具：12state_scroll；不属于项目CTest集合 |
| [third_party/libvterm/t/13state_edit.test](third_party/libvterm/t/13state_edit.test) | 上游libvterm回归夹具：13state_edit；不属于项目CTest集合 |
| [third_party/libvterm/t/14state_encoding.test](third_party/libvterm/t/14state_encoding.test) | 上游libvterm回归夹具：14state_encoding；不属于项目CTest集合 |
| [third_party/libvterm/t/15state_mode.test](third_party/libvterm/t/15state_mode.test) | 上游libvterm回归夹具：15state_mode；不属于项目CTest集合 |
| [third_party/libvterm/t/16state_resize.test](third_party/libvterm/t/16state_resize.test) | 上游libvterm回归夹具：16state_resize；不属于项目CTest集合 |
| [third_party/libvterm/t/17state_mouse.test](third_party/libvterm/t/17state_mouse.test) | 上游libvterm回归夹具：17state_mouse；不属于项目CTest集合 |
| [third_party/libvterm/t/18state_termprops.test](third_party/libvterm/t/18state_termprops.test) | 上游libvterm回归夹具：18state_termprops；不属于项目CTest集合 |
| [third_party/libvterm/t/20state_wrapping.test](third_party/libvterm/t/20state_wrapping.test) | 上游libvterm回归夹具：20state_wrapping；不属于项目CTest集合 |
| [third_party/libvterm/t/21state_tabstops.test](third_party/libvterm/t/21state_tabstops.test) | 上游libvterm回归夹具：21state_tabstops；不属于项目CTest集合 |
| [third_party/libvterm/t/22state_save.test](third_party/libvterm/t/22state_save.test) | 上游libvterm回归夹具：22state_save；不属于项目CTest集合 |
| [third_party/libvterm/t/25state_input.test](third_party/libvterm/t/25state_input.test) | 上游libvterm回归夹具：25state_input；不属于项目CTest集合 |
| [third_party/libvterm/t/26state_query.test](third_party/libvterm/t/26state_query.test) | 上游libvterm回归夹具：26state_query；不属于项目CTest集合 |
| [third_party/libvterm/t/27state_reset.test](third_party/libvterm/t/27state_reset.test) | 上游libvterm回归夹具：27state_reset；不属于项目CTest集合 |
| [third_party/libvterm/t/28state_dbl_wh.test](third_party/libvterm/t/28state_dbl_wh.test) | 上游libvterm回归夹具：28state_dbl_wh；不属于项目CTest集合 |
| [third_party/libvterm/t/29state_fallback.test](third_party/libvterm/t/29state_fallback.test) | 上游libvterm回归夹具：29state_fallback；不属于项目CTest集合 |
| [third_party/libvterm/t/30state_pen.test](third_party/libvterm/t/30state_pen.test) | 上游libvterm回归夹具：30state_pen；不属于项目CTest集合 |
| [third_party/libvterm/t/31state_rep.test](third_party/libvterm/t/31state_rep.test) | 上游libvterm回归夹具：31state_rep；不属于项目CTest集合 |
| [third_party/libvterm/t/32state_flow.test](third_party/libvterm/t/32state_flow.test) | 上游libvterm回归夹具：32state_flow；不属于项目CTest集合 |
| [third_party/libvterm/t/40state_selection.test](third_party/libvterm/t/40state_selection.test) | 上游libvterm回归夹具：40state_selection；不属于项目CTest集合 |
| [third_party/libvterm/t/60screen_ascii.test](third_party/libvterm/t/60screen_ascii.test) | 上游libvterm回归夹具：60screen_ascii；不属于项目CTest集合 |
| [third_party/libvterm/t/61screen_unicode.test](third_party/libvterm/t/61screen_unicode.test) | 上游libvterm回归夹具：61screen_unicode；不属于项目CTest集合 |
| [third_party/libvterm/t/62screen_damage.test](third_party/libvterm/t/62screen_damage.test) | 上游libvterm回归夹具：62screen_damage；不属于项目CTest集合 |
| [third_party/libvterm/t/63screen_resize.test](third_party/libvterm/t/63screen_resize.test) | 上游libvterm回归夹具：63screen_resize；不属于项目CTest集合 |
| [third_party/libvterm/t/64screen_pen.test](third_party/libvterm/t/64screen_pen.test) | 上游libvterm回归夹具：64screen_pen；不属于项目CTest集合 |
| [third_party/libvterm/t/65screen_protect.test](third_party/libvterm/t/65screen_protect.test) | 上游libvterm回归夹具：65screen_protect；不属于项目CTest集合 |
| [third_party/libvterm/t/66screen_extent.test](third_party/libvterm/t/66screen_extent.test) | 上游libvterm回归夹具：66screen_extent；不属于项目CTest集合 |
| [third_party/libvterm/t/67screen_dbl_wh.test](third_party/libvterm/t/67screen_dbl_wh.test) | 上游libvterm回归夹具：67screen_dbl_wh；不属于项目CTest集合 |
| [third_party/libvterm/t/68screen_termprops.test](third_party/libvterm/t/68screen_termprops.test) | 上游libvterm回归夹具：68screen_termprops；不属于项目CTest集合 |
| [third_party/libvterm/t/69screen_pushline.test](third_party/libvterm/t/69screen_pushline.test) | 上游libvterm回归夹具：69screen_pushline；不属于项目CTest集合 |
| [third_party/libvterm/t/69screen_reflow.test](third_party/libvterm/t/69screen_reflow.test) | 上游libvterm回归夹具：69screen_reflow；不属于项目CTest集合 |
| [third_party/libvterm/t/90vttest_01-movement-1.test](third_party/libvterm/t/90vttest_01-movement-1.test) | 上游libvterm回归夹具：90vttest_01-movement-1；不属于项目CTest集合 |
| [third_party/libvterm/t/90vttest_01-movement-2.test](third_party/libvterm/t/90vttest_01-movement-2.test) | 上游libvterm回归夹具：90vttest_01-movement-2；不属于项目CTest集合 |
| [third_party/libvterm/t/90vttest_01-movement-3.test](third_party/libvterm/t/90vttest_01-movement-3.test) | 上游libvterm回归夹具：90vttest_01-movement-3；不属于项目CTest集合 |
| [third_party/libvterm/t/90vttest_01-movement-4.test](third_party/libvterm/t/90vttest_01-movement-4.test) | 上游libvterm回归夹具：90vttest_01-movement-4；不属于项目CTest集合 |
| [third_party/libvterm/t/90vttest_02-screen-1.test](third_party/libvterm/t/90vttest_02-screen-1.test) | 上游libvterm回归夹具：90vttest_02-screen-1；不属于项目CTest集合 |
| [third_party/libvterm/t/90vttest_02-screen-2.test](third_party/libvterm/t/90vttest_02-screen-2.test) | 上游libvterm回归夹具：90vttest_02-screen-2；不属于项目CTest集合 |
| [third_party/libvterm/t/90vttest_02-screen-3.test](third_party/libvterm/t/90vttest_02-screen-3.test) | 上游libvterm回归夹具：90vttest_02-screen-3；不属于项目CTest集合 |
| [third_party/libvterm/t/90vttest_02-screen-4.test](third_party/libvterm/t/90vttest_02-screen-4.test) | 上游libvterm回归夹具：90vttest_02-screen-4；不属于项目CTest集合 |
| [third_party/libvterm/t/92lp1640917.test](third_party/libvterm/t/92lp1640917.test) | 上游libvterm回归夹具：92lp1640917；不属于项目CTest集合 |
| [third_party/libvterm/t/harness.c](third_party/libvterm/t/harness.c) | 上游libvterm测试驱动 |
| [third_party/libvterm/t/run-test.pl](third_party/libvterm/t/run-test.pl) | 上游libvterm夹具执行器 |
| [third_party/libvterm/tbl2inc_c.pl](third_party/libvterm/tbl2inc_c.pl) | 上游字符映射表转C数据脚本 |
| [third_party/libvterm/vterm.pc.in](third_party/libvterm/vterm.pc.in) | 第三方pkg-config元数据或生成模板 |
| [third_party/mbedtls/include/everest/Hacl_Curve25519.h](third_party/mbedtls/include/everest/Hacl_Curve25519.h) | 第三方 mbedtls 的 Hacl_Curve25519 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/everest/everest.h](third_party/mbedtls/include/everest/everest.h) | 第三方 mbedtls 的 everest 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/everest/kremlib.h](third_party/mbedtls/include/everest/kremlib.h) | 第三方 mbedtls 的 kremlib 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/everest/kremlib/FStar_UInt128.h](third_party/mbedtls/include/everest/kremlib/FStar_UInt128.h) | 第三方 mbedtls 的 FStar_UInt128 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/everest/kremlib/FStar_UInt64_FStar_UInt32_FStar_UInt16_FStar_UInt8.h](third_party/mbedtls/include/everest/kremlib/FStar_UInt64_FStar_UInt32_FStar_UInt16_FStar_UInt8.h) | 第三方 mbedtls 的 FStar_UInt64_FStar_UInt32_FStar_UInt16_FStar_UInt8 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/everest/kremlin/c_endianness.h](third_party/mbedtls/include/everest/kremlin/c_endianness.h) | 第三方 mbedtls 的 c_endianness 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/everest/kremlin/internal/builtin.h](third_party/mbedtls/include/everest/kremlin/internal/builtin.h) | 第三方 mbedtls 的 builtin 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/everest/kremlin/internal/callconv.h](third_party/mbedtls/include/everest/kremlin/internal/callconv.h) | 第三方 mbedtls 的 callconv 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/everest/kremlin/internal/compat.h](third_party/mbedtls/include/everest/kremlin/internal/compat.h) | 第三方 mbedtls 的 compat 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/everest/kremlin/internal/debug.h](third_party/mbedtls/include/everest/kremlin/internal/debug.h) | 第三方 mbedtls 的 debug 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/everest/kremlin/internal/target.h](third_party/mbedtls/include/everest/kremlin/internal/target.h) | 第三方 mbedtls 的 target 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/everest/kremlin/internal/types.h](third_party/mbedtls/include/everest/kremlin/internal/types.h) | 第三方 mbedtls 的 types 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/everest/kremlin/internal/wasmsupport.h](third_party/mbedtls/include/everest/kremlin/internal/wasmsupport.h) | 第三方 mbedtls 的 wasmsupport 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/everest/vs2013/Hacl_Curve25519.h](third_party/mbedtls/include/everest/vs2013/Hacl_Curve25519.h) | 第三方 mbedtls 的 Hacl_Curve25519 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/everest/x25519.h](third_party/mbedtls/include/everest/x25519.h) | 第三方 mbedtls 的 x25519 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/aes.h](third_party/mbedtls/include/mbedtls/aes.h) | 第三方 mbedtls 的 aes 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/aria.h](third_party/mbedtls/include/mbedtls/aria.h) | 第三方 mbedtls 的 aria 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/asn1.h](third_party/mbedtls/include/mbedtls/asn1.h) | 第三方 mbedtls 的 asn1 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/asn1write.h](third_party/mbedtls/include/mbedtls/asn1write.h) | 第三方 mbedtls 的 asn1write 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/base64.h](third_party/mbedtls/include/mbedtls/base64.h) | 第三方 mbedtls 的 base64 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/bignum.h](third_party/mbedtls/include/mbedtls/bignum.h) | 第三方 mbedtls 的 bignum 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/block_cipher.h](third_party/mbedtls/include/mbedtls/block_cipher.h) | 第三方 mbedtls 的 block_cipher 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/build_info.h](third_party/mbedtls/include/mbedtls/build_info.h) | 第三方 mbedtls 的 build_info 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/camellia.h](third_party/mbedtls/include/mbedtls/camellia.h) | 第三方 mbedtls 的 camellia 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/ccm.h](third_party/mbedtls/include/mbedtls/ccm.h) | 第三方 mbedtls 的 ccm 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/chacha20.h](third_party/mbedtls/include/mbedtls/chacha20.h) | 第三方 mbedtls 的 chacha20 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/chachapoly.h](third_party/mbedtls/include/mbedtls/chachapoly.h) | 第三方 mbedtls 的 chachapoly 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/check_config.h](third_party/mbedtls/include/mbedtls/check_config.h) | 第三方 mbedtls 的 check_config 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/cipher.h](third_party/mbedtls/include/mbedtls/cipher.h) | 第三方 mbedtls 的 cipher 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/cmac.h](third_party/mbedtls/include/mbedtls/cmac.h) | 第三方 mbedtls 的 cmac 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/compat-2.x.h](third_party/mbedtls/include/mbedtls/compat-2.x.h) | 第三方 mbedtls 的 compat-2.x 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/config_adjust_legacy_crypto.h](third_party/mbedtls/include/mbedtls/config_adjust_legacy_crypto.h) | 第三方 mbedtls 的 config_adjust_legacy_crypto 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/config_adjust_legacy_from_psa.h](third_party/mbedtls/include/mbedtls/config_adjust_legacy_from_psa.h) | 第三方 mbedtls 的 config_adjust_legacy_from_psa 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/config_adjust_psa_from_legacy.h](third_party/mbedtls/include/mbedtls/config_adjust_psa_from_legacy.h) | 第三方 mbedtls 的 config_adjust_psa_from_legacy 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/config_adjust_psa_superset_legacy.h](third_party/mbedtls/include/mbedtls/config_adjust_psa_superset_legacy.h) | 第三方 mbedtls 的 config_adjust_psa_superset_legacy 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/config_adjust_ssl.h](third_party/mbedtls/include/mbedtls/config_adjust_ssl.h) | 第三方 mbedtls 的 config_adjust_ssl 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/config_adjust_x509.h](third_party/mbedtls/include/mbedtls/config_adjust_x509.h) | 第三方 mbedtls 的 config_adjust_x509 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/config_psa.h](third_party/mbedtls/include/mbedtls/config_psa.h) | 第三方 mbedtls 的 config_psa 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/constant_time.h](third_party/mbedtls/include/mbedtls/constant_time.h) | 第三方 mbedtls 的 constant_time 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/ctr_drbg.h](third_party/mbedtls/include/mbedtls/ctr_drbg.h) | 第三方 mbedtls 的 ctr_drbg 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/debug.h](third_party/mbedtls/include/mbedtls/debug.h) | 第三方 mbedtls 的 debug 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/des.h](third_party/mbedtls/include/mbedtls/des.h) | 第三方 mbedtls 的 des 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/dhm.h](third_party/mbedtls/include/mbedtls/dhm.h) | 第三方 mbedtls 的 dhm 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/ecdh.h](third_party/mbedtls/include/mbedtls/ecdh.h) | 第三方 mbedtls 的 ecdh 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/ecdsa.h](third_party/mbedtls/include/mbedtls/ecdsa.h) | 第三方 mbedtls 的 ecdsa 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/ecjpake.h](third_party/mbedtls/include/mbedtls/ecjpake.h) | 第三方 mbedtls 的 ecjpake 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/ecp.h](third_party/mbedtls/include/mbedtls/ecp.h) | 第三方 mbedtls 的 ecp 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/entropy.h](third_party/mbedtls/include/mbedtls/entropy.h) | 第三方 mbedtls 的 entropy 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/error.h](third_party/mbedtls/include/mbedtls/error.h) | 第三方 mbedtls 的 error 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/gcm.h](third_party/mbedtls/include/mbedtls/gcm.h) | 第三方 mbedtls 的 gcm 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/hkdf.h](third_party/mbedtls/include/mbedtls/hkdf.h) | 第三方 mbedtls 的 hkdf 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/hmac_drbg.h](third_party/mbedtls/include/mbedtls/hmac_drbg.h) | 第三方 mbedtls 的 hmac_drbg 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/lms.h](third_party/mbedtls/include/mbedtls/lms.h) | 第三方 mbedtls 的 lms 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/mbedtls_config.h](third_party/mbedtls/include/mbedtls/mbedtls_config.h) | 第三方 mbedtls 的 mbedtls_config 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/md.h](third_party/mbedtls/include/mbedtls/md.h) | 第三方 mbedtls 的 md 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/md5.h](third_party/mbedtls/include/mbedtls/md5.h) | 第三方 mbedtls 的 md5 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/memory_buffer_alloc.h](third_party/mbedtls/include/mbedtls/memory_buffer_alloc.h) | 第三方 mbedtls 的 memory_buffer_alloc 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/net_sockets.h](third_party/mbedtls/include/mbedtls/net_sockets.h) | 第三方 mbedtls 的 net_sockets 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/nist_kw.h](third_party/mbedtls/include/mbedtls/nist_kw.h) | 第三方 mbedtls 的 nist_kw 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/oid.h](third_party/mbedtls/include/mbedtls/oid.h) | 第三方 mbedtls 的 oid 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/pem.h](third_party/mbedtls/include/mbedtls/pem.h) | 第三方 mbedtls 的 pem 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/pk.h](third_party/mbedtls/include/mbedtls/pk.h) | 第三方 mbedtls 的 pk 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/pkcs12.h](third_party/mbedtls/include/mbedtls/pkcs12.h) | 第三方 mbedtls 的 pkcs12 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/pkcs5.h](third_party/mbedtls/include/mbedtls/pkcs5.h) | 第三方 mbedtls 的 pkcs5 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/pkcs7.h](third_party/mbedtls/include/mbedtls/pkcs7.h) | 第三方 mbedtls 的 pkcs7 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/platform.h](third_party/mbedtls/include/mbedtls/platform.h) | 第三方 mbedtls 的 platform 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/platform_time.h](third_party/mbedtls/include/mbedtls/platform_time.h) | 第三方 mbedtls 的 platform_time 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/platform_util.h](third_party/mbedtls/include/mbedtls/platform_util.h) | 第三方 mbedtls 的 platform_util 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/poly1305.h](third_party/mbedtls/include/mbedtls/poly1305.h) | 第三方 mbedtls 的 poly1305 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/private_access.h](third_party/mbedtls/include/mbedtls/private_access.h) | 第三方 mbedtls 的 private_access 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/psa_util.h](third_party/mbedtls/include/mbedtls/psa_util.h) | 第三方 mbedtls 的 psa_util 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/ripemd160.h](third_party/mbedtls/include/mbedtls/ripemd160.h) | 第三方 mbedtls 的 ripemd160 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/rsa.h](third_party/mbedtls/include/mbedtls/rsa.h) | 第三方 mbedtls 的 rsa 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/sha1.h](third_party/mbedtls/include/mbedtls/sha1.h) | 第三方 mbedtls 的 sha1 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/sha256.h](third_party/mbedtls/include/mbedtls/sha256.h) | 第三方 mbedtls 的 sha256 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/sha3.h](third_party/mbedtls/include/mbedtls/sha3.h) | 第三方 mbedtls 的 sha3 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/sha512.h](third_party/mbedtls/include/mbedtls/sha512.h) | 第三方 mbedtls 的 sha512 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/ssl.h](third_party/mbedtls/include/mbedtls/ssl.h) | 第三方 mbedtls 的 ssl 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/ssl_cache.h](third_party/mbedtls/include/mbedtls/ssl_cache.h) | 第三方 mbedtls 的 ssl_cache 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/ssl_ciphersuites.h](third_party/mbedtls/include/mbedtls/ssl_ciphersuites.h) | 第三方 mbedtls 的 ssl_ciphersuites 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/ssl_cookie.h](third_party/mbedtls/include/mbedtls/ssl_cookie.h) | 第三方 mbedtls 的 ssl_cookie 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/ssl_ticket.h](third_party/mbedtls/include/mbedtls/ssl_ticket.h) | 第三方 mbedtls 的 ssl_ticket 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/threading.h](third_party/mbedtls/include/mbedtls/threading.h) | 第三方 mbedtls 的 threading 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/timing.h](third_party/mbedtls/include/mbedtls/timing.h) | 第三方 mbedtls 的 timing 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/version.h](third_party/mbedtls/include/mbedtls/version.h) | 第三方 mbedtls 的 version 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/x509.h](third_party/mbedtls/include/mbedtls/x509.h) | 第三方 mbedtls 的 x509 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/x509_crl.h](third_party/mbedtls/include/mbedtls/x509_crl.h) | 第三方 mbedtls 的 x509_crl 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/x509_crt.h](third_party/mbedtls/include/mbedtls/x509_crt.h) | 第三方 mbedtls 的 x509_crt 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/mbedtls/x509_csr.h](third_party/mbedtls/include/mbedtls/x509_csr.h) | 第三方 mbedtls 的 x509_csr 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/psa/build_info.h](third_party/mbedtls/include/psa/build_info.h) | 第三方 mbedtls 的 build_info 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/psa/crypto.h](third_party/mbedtls/include/psa/crypto.h) | 第三方 mbedtls 的 crypto 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/psa/crypto_adjust_auto_enabled.h](third_party/mbedtls/include/psa/crypto_adjust_auto_enabled.h) | 第三方 mbedtls 的 crypto_adjust_auto_enabled 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/psa/crypto_adjust_config_dependencies.h](third_party/mbedtls/include/psa/crypto_adjust_config_dependencies.h) | 第三方 mbedtls 的 crypto_adjust_config_dependencies 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/psa/crypto_adjust_config_key_pair_types.h](third_party/mbedtls/include/psa/crypto_adjust_config_key_pair_types.h) | 第三方 mbedtls 的 crypto_adjust_config_key_pair_types 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/psa/crypto_adjust_config_synonyms.h](third_party/mbedtls/include/psa/crypto_adjust_config_synonyms.h) | 第三方 mbedtls 的 crypto_adjust_config_synonyms 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/psa/crypto_builtin_composites.h](third_party/mbedtls/include/psa/crypto_builtin_composites.h) | 第三方 mbedtls 的 crypto_builtin_composites 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/psa/crypto_builtin_key_derivation.h](third_party/mbedtls/include/psa/crypto_builtin_key_derivation.h) | 第三方 mbedtls 的 crypto_builtin_key_derivation 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/psa/crypto_builtin_primitives.h](third_party/mbedtls/include/psa/crypto_builtin_primitives.h) | 第三方 mbedtls 的 crypto_builtin_primitives 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/psa/crypto_compat.h](third_party/mbedtls/include/psa/crypto_compat.h) | 第三方 mbedtls 的 crypto_compat 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/psa/crypto_config.h](third_party/mbedtls/include/psa/crypto_config.h) | 第三方 mbedtls 的 crypto_config 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/psa/crypto_driver_common.h](third_party/mbedtls/include/psa/crypto_driver_common.h) | 第三方 mbedtls 的 crypto_driver_common 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/psa/crypto_driver_contexts_composites.h](third_party/mbedtls/include/psa/crypto_driver_contexts_composites.h) | 第三方 mbedtls 的 crypto_driver_contexts_composites 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/psa/crypto_driver_contexts_key_derivation.h](third_party/mbedtls/include/psa/crypto_driver_contexts_key_derivation.h) | 第三方 mbedtls 的 crypto_driver_contexts_key_derivation 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/psa/crypto_driver_contexts_primitives.h](third_party/mbedtls/include/psa/crypto_driver_contexts_primitives.h) | 第三方 mbedtls 的 crypto_driver_contexts_primitives 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/psa/crypto_extra.h](third_party/mbedtls/include/psa/crypto_extra.h) | 第三方 mbedtls 的 crypto_extra 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/psa/crypto_legacy.h](third_party/mbedtls/include/psa/crypto_legacy.h) | 第三方 mbedtls 的 crypto_legacy 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/psa/crypto_platform.h](third_party/mbedtls/include/psa/crypto_platform.h) | 第三方 mbedtls 的 crypto_platform 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/psa/crypto_se_driver.h](third_party/mbedtls/include/psa/crypto_se_driver.h) | 第三方 mbedtls 的 crypto_se_driver 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/psa/crypto_sizes.h](third_party/mbedtls/include/psa/crypto_sizes.h) | 第三方 mbedtls 的 crypto_sizes 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/psa/crypto_struct.h](third_party/mbedtls/include/psa/crypto_struct.h) | 第三方 mbedtls 的 crypto_struct 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/psa/crypto_types.h](third_party/mbedtls/include/psa/crypto_types.h) | 第三方 mbedtls 的 crypto_types 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/include/psa/crypto_values.h](third_party/mbedtls/include/psa/crypto_values.h) | 第三方 mbedtls 的 crypto_values 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/mbedtls/lib/cmake/MbedTLS/MbedTLSConfig.cmake](third_party/mbedtls/lib/cmake/MbedTLS/MbedTLSConfig.cmake) | 第三方已安装CMake包配置/目标导出（MbedTLSConfig.cmake） |
| [third_party/mbedtls/lib/cmake/MbedTLS/MbedTLSConfigVersion.cmake](third_party/mbedtls/lib/cmake/MbedTLS/MbedTLSConfigVersion.cmake) | 第三方已安装CMake包配置/目标导出（MbedTLSConfigVersion.cmake） |
| [third_party/mbedtls/lib/cmake/MbedTLS/MbedTLSTargets-release.cmake](third_party/mbedtls/lib/cmake/MbedTLS/MbedTLSTargets-release.cmake) | 第三方已安装CMake包配置/目标导出（MbedTLSTargets-release.cmake） |
| [third_party/mbedtls/lib/cmake/MbedTLS/MbedTLSTargets.cmake](third_party/mbedtls/lib/cmake/MbedTLS/MbedTLSTargets.cmake) | 第三方已安装CMake包配置/目标导出（MbedTLSTargets.cmake） |
| [third_party/mbedtls/lib/libeverest.a](third_party/mbedtls/lib/libeverest.a) | 第三方链接库（libeverest.a）；静态库或导入库属性按文件名区分，删除前需核对链接依赖 |
| [third_party/mbedtls/lib/libmbedcrypto.a](third_party/mbedtls/lib/libmbedcrypto.a) | 第三方链接库（libmbedcrypto.a）；静态库或导入库属性按文件名区分，删除前需核对链接依赖 |
| [third_party/mbedtls/lib/libmbedtls.a](third_party/mbedtls/lib/libmbedtls.a) | 第三方链接库（libmbedtls.a）；静态库或导入库属性按文件名区分，删除前需核对链接依赖 |
| [third_party/mbedtls/lib/libmbedx509.a](third_party/mbedtls/lib/libmbedx509.a) | 第三方链接库（libmbedx509.a）；静态库或导入库属性按文件名区分，删除前需核对链接依赖 |
| [third_party/mbedtls/lib/libp256m.a](third_party/mbedtls/lib/libp256m.a) | 第三方链接库（libp256m.a）；静态库或导入库属性按文件名区分，删除前需核对链接依赖 |
| [third_party/mbedtls/lib/pkgconfig/mbedcrypto.pc](third_party/mbedtls/lib/pkgconfig/mbedcrypto.pc) | 第三方pkg-config元数据或生成模板 |
| [third_party/mbedtls/lib/pkgconfig/mbedtls.pc](third_party/mbedtls/lib/pkgconfig/mbedtls.pc) | 第三方pkg-config元数据或生成模板 |
| [third_party/mbedtls/lib/pkgconfig/mbedx509.pc](third_party/mbedtls/lib/pkgconfig/mbedx509.pc) | 第三方pkg-config元数据或生成模板 |
| [third_party/src/libssh-0.11.3.tar.gz](third_party/src/libssh-0.11.3.tar.gz) | 第三方源码归档，供依赖重建；压缩格式各自被构建分支引用 |
| [third_party/src/mbedtls-3.6.7.tar.bz2](third_party/src/mbedtls-3.6.7.tar.bz2) | 第三方源码归档，供依赖重建；压缩格式各自被构建分支引用 |
| [third_party/src/mbedtls-3.6.7.tar.gz](third_party/src/mbedtls-3.6.7.tar.gz) | 第三方源码归档，供依赖重建；压缩格式各自被构建分支引用 |
| [third_party/src/zlib-1.3.1.tar.gz](third_party/src/zlib-1.3.1.tar.gz) | 第三方源码归档，供依赖重建；压缩格式各自被构建分支引用 |
| [third_party/zlib/bin/libzlib.dll](third_party/zlib/bin/libzlib.dll) | 第三方动态库发布副产物；当前主程序构建选择静态链接，保留供依赖包完整性核对 |
| [third_party/zlib/include/zconf.h](third_party/zlib/include/zconf.h) | 第三方 zlib 的 zconf 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/zlib/include/zlib.h](third_party/zlib/include/zlib.h) | 第三方 zlib 的 zlib 接口/类型或构建配置头；按依赖原包保留 |
| [third_party/zlib/lib/libzlib.dll.a](third_party/zlib/lib/libzlib.dll.a) | 第三方链接库（libzlib.dll.a）；静态库或导入库属性按文件名区分，删除前需核对链接依赖 |
| [third_party/zlib/lib/libzlibstatic.a](third_party/zlib/lib/libzlibstatic.a) | 第三方链接库（libzlibstatic.a）；静态库或导入库属性按文件名区分，删除前需核对链接依赖 |
| [third_party/zlib/share/man/man3/zlib.3](third_party/zlib/share/man/man3/zlib.3) | 上游zlib手册页 |
| [third_party/zlib/share/pkgconfig/zlib.pc](third_party/zlib/share/pkgconfig/zlib.pc) | 第三方pkg-config元数据或生成模板 |
| [tools/build_deps.sh](tools/build_deps.sh) | MinGW依赖下载、解包与静态编译脚本；会联网，非离线测试 |
| [tools/inspect_config.c](tools/inspect_config.c) | 配置解析诊断工具 |
| [tools/mock_run.c](tools/mock_run.c) | 供界面手工验收使用的回环SSH模拟服务端 |
| [tools/real_check.c](tools/real_check.c) | 真实SSH服务器命令行验收工具，使用环境凭据，不属于自动测试 |
| [tools/ssh_test_gui.c](tools/ssh_test_gui.c) | 真实SSH连接手工验收GUI |
| [tools/ssh_test_gui.manifest](tools/ssh_test_gui.manifest) | 手工验收GUI的Windows清单 |
| [tools/ssh_test_gui.rc](tools/ssh_test_gui.rc) | 手工验收GUI的资源脚本 |
| [ui/WIN32_UI_PLAN.md](ui/WIN32_UI_PLAN.md) | Win32 界面实施计划与验收口径 |

## 本轮新增维护文档

| 文件 | 作用 |
|---|---|
| [FILES.md](FILES.md) | 本逐文件职责清单 |
| [OPTIMIZATION.md](OPTIMIZATION.md) | 本轮安全、结构、性能、清理、验证与回滚记录 |
