#ifndef PF_UI_TRAY_H
#define PF_UI_TRAY_H

#include <windows.h>

/* Posted by the tray menu to the main window. */
#define PF_WM_TRAY_EVENT       (WM_APP + 30)
#define PF_WM_TRAY_TOGGLE      (WM_APP + 31)
#define PF_WM_TRAY_CONNECT     (WM_APP + 32)
#define PF_WM_TRAY_RULES_START (WM_APP + 33)
#define PF_WM_TRAY_RULES_STOP  (WM_APP + 34)
#define PF_WM_TRAY_EXIT        (WM_APP + 35)

typedef struct {
    int online;         /* session ready */
    int busy;           /* connecting / retrying */
    int rules_total;
    int rules_enabled;
    int window_visible;
} pf_tray_state;

/* Adds the notification icon. Returns 0 on success. */
int pf_tray_init(HWND owner);
/* 功能：移除托盘图标。 */
void pf_tray_shutdown(void);
/* Re-adds the icon after Explorer restarts. */
void pf_tray_rebuild(void);
/* 功能：更新托盘菜单使用的状态快照。 */
void pf_tray_set_state(const pf_tray_state *state);
/* Handles PF_WM_TRAY_EVENT; lparam carries the icon mouse message. */
void pf_tray_handle(WPARAM wparam, LPARAM lparam);
/* Shows a balloon at most once per process run. */
void pf_tray_balloon(const wchar_t *title, const wchar_t *text);
/* Writes or removes HKCU\...\Run\PortFwd. Returns 0 on success. */
int pf_tray_autostart_apply(int enabled);

#endif /* PF_UI_TRAY_H */
