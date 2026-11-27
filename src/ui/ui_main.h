#ifndef PF_UI_MAIN_H
#define PF_UI_MAIN_H

#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PF_UI_WINDOW_CLASS L"PortFwdMainWindow"
#define PF_UI_WINDOW_TITLE L"SSH 端口转发系统  ·  v2.0.0"

/* Result of pf_ui_close_ask. PF_UI_CLOSE_TRAY already hides the shell window
   and raises the tray balloon; the caller only destroys it for
   PF_UI_CLOSE_QUIT, after calling pf_ui_shutdown. */
enum {
    PF_UI_CLOSE_CANCEL = 0,
    PF_UI_CLOSE_TRAY = 1,
    PF_UI_CLOSE_QUIT = 2
};

/* Call after pf_app_init and before showing the window. */
void pf_ui_prepare(void);

/* Window procedure for the shell: theme, layout, painting and WM_APP log
   delivery. Registration and the message loop stay in main.c. */
LRESULT CALLBACK pf_ui_window_proc(HWND window, UINT message, WPARAM wparam,
                                   LPARAM lparam);

/* Shows the close confirmation and acts on the "minimize to tray" choice.
   Lets a host frame own the window while keeping one copy of the dialog. */
int pf_ui_close_ask(void);

/* Stops the control thread and discards queued log and terminal messages.
   Does not destroy any window. */
void pf_ui_shutdown(void);

/* Re-applies fonts, metrics and layout for a new DPI. Sent by the Win32
   window itself on WM_DPICHANGED; an MFC frame forwards its own WM_DPICHANGED
   here instead, because child windows do not receive one. */
void pf_ui_apply_dpi(UINT dpi);

/* Default window rectangle: 1120x740 logical pixels, centred on and clamped
   to the primary monitor work area. Used by both shells before the window
   exists and again once its DPI is known. */
void pf_ui_default_window_rect(UINT dpi, RECT *rc);

/* Minimum tracking size in physical pixels, clamped to the work area of the
   window's monitor so a small screen can still show the whole window. */
void pf_ui_min_track_size(HWND window, POINT *size);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* PF_UI_MAIN_H */
