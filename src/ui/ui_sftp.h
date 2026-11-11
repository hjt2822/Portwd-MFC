#ifndef PF_UI_SFTP_H
#define PF_UI_SFTP_H
#include <windows.h>
void pf_ui_sftp_layout(HWND parent, RECT area, int visible);
void pf_ui_sftp_poll(void);
void pf_ui_sftp_command(unsigned id);
void pf_ui_sftp_activate(void);
#endif
