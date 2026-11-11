#ifndef PF_UI_MAIN_H
#define PF_UI_MAIN_H

#include <windows.h>

#define PF_UI_WINDOW_CLASS L"PortFwdMainWindow"
#define PF_UI_WINDOW_TITLE L"SSH 端口转发系统  ·  v2.0.0"

/* Call after pf_app_init and before showing the window. */
void pf_ui_prepare(void);

/* Window procedure for the shell: theme, layout, painting and WM_APP log
   delivery. Registration and the message loop stay in main.c. */
LRESULT CALLBACK pf_ui_window_proc(HWND window, UINT message, WPARAM wparam,
                                   LPARAM lparam);

#endif /* PF_UI_MAIN_H */
