#ifndef PF_UI_SFTP_H
#define PF_UI_SFTP_H
#include <windows.h>
/* 功能：创建并定位 SFTP 面板，visible 控制显示或隐藏。 */
void pf_ui_sftp_layout(HWND parent, RECT area, int visible);
/* 功能：轮询 SFTP 状态并刷新界面。 */
void pf_ui_sftp_poll(void);
/* 功能：处理 SFTP 面板命令（按钮或回车触发）。 */
void pf_ui_sftp_command(unsigned id);
/* 功能：打开文件列表中选中的目录或符号链接。 */
void pf_ui_sftp_activate(void);
#endif
