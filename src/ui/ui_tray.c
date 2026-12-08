#include "ui_tray.h"

#include "log.h"

#include <shellapi.h>
#include <stdio.h>
#include <string.h>

#define PF_TRAY_ICON_ID 1
#define PF_TRAY_ICON_RES 101
#define PF_TRAY_TOOLTIP L"端口转发系统"
#define PF_TRAY_RUN_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define PF_TRAY_RUN_VALUE L"PortFwd"

static HWND g_owner;
static int g_added;
static int g_balloon_shown;
static pf_tray_state g_state;

/* 功能：填充托盘图标结构体（窗口、图标、回调消息、提示文字），供各操作复用。 */
static void fill_icon(NOTIFYICONDATAW *nid)
{
    ZeroMemory(nid, sizeof(*nid));
    nid->cbSize = sizeof(*nid);
    nid->hWnd = g_owner;
    nid->uID = PF_TRAY_ICON_ID;
    nid->uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid->uCallbackMessage = PF_WM_TRAY_EVENT;
    nid->hIcon = (HICON)LoadImageW(GetModuleHandleW(NULL),
                                  MAKEINTRESOURCEW(PF_TRAY_ICON_RES), IMAGE_ICON,
                                  GetSystemMetrics(SM_CXSMICON),
                                  GetSystemMetrics(SM_CYSMICON), 0);
    if (nid->hIcon == NULL)
        nid->hIcon = LoadIconW(NULL, IDI_APPLICATION);
    wcscpy(nid->szTip, PF_TRAY_TOOLTIP);
}

/* 功能：向任务栏注册托盘图标；成功返回 0，失败返回 -1。 */
int pf_tray_init(HWND owner)
{
    NOTIFYICONDATAW nid;

    if (owner == NULL)
        return -1;
    g_owner = owner;
    fill_icon(&nid);
    if (Shell_NotifyIconW(NIM_ADD, &nid) == FALSE)
        return -1;
    g_added = 1;
    return 0;
}

/* 功能：从任务栏移除托盘图标。 */
void pf_tray_shutdown(void)
{
    NOTIFYICONDATAW nid;

    if (!g_added)
        return;
    fill_icon(&nid);
    nid.uFlags = 0;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    g_added = 0;
}

/* 功能：资源管理器重启后重新注册托盘图标，失败时记录警告日志。 */
void pf_tray_rebuild(void)
{
    if (g_owner == NULL)
        return;
    g_added = 0;
    if (pf_tray_init(g_owner) != 0)
        pf_log_write(PF_LOG_WARN, "任务栏重建后无法恢复托盘图标");
}

/* 功能：保存托盘菜单所需的界面状态快照（在线、忙碌、规则数、窗口是否可见）。 */
void pf_tray_set_state(const pf_tray_state *state)
{
    if (state != NULL)
        g_state = *state;
}

/* 功能：显示一次气泡通知；每次进程运行只显示一次。 */
void pf_tray_balloon(const wchar_t *title, const wchar_t *text)
{
    NOTIFYICONDATAW nid;

    if (!g_added || g_balloon_shown || text == NULL)
        return;
    g_balloon_shown = 1;
    fill_icon(&nid);
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = NIIF_INFO;
    nid.uTimeout = 5000;
    wcsncpy(nid.szInfoTitle,
            title != NULL ? title : PF_TRAY_TOOLTIP,
            sizeof(nid.szInfoTitle) / sizeof(nid.szInfoTitle[0]) - 1);
    wcsncpy(nid.szInfo, text,
            sizeof(nid.szInfo) / sizeof(nid.szInfo[0]) - 1);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

/* 功能：处理托盘图标事件：双击切换主窗口，右键弹出菜单并投递对应命令消息。 */
void pf_tray_handle(WPARAM wparam, LPARAM lparam)
{
    HMENU menu;
    UINT command = 0;
    POINT pt;

    (void)wparam;
    if (lparam == WM_LBUTTONDBLCLK) {
        PostMessageW(g_owner, PF_WM_TRAY_TOGGLE, 0, 0);
        return;
    }
    if (lparam != WM_RBUTTONUP && lparam != WM_CONTEXTMENU)
        return;

    menu = CreatePopupMenu();
    if (menu == NULL)
        return;
    AppendMenuW(menu, MF_STRING, 1,
                g_state.window_visible ? L"隐藏主窗口" : L"显示主窗口");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, 2, g_state.online ? L"断开会话" : L"建立会话");
    AppendMenuW(menu, MF_STRING | (g_state.online ? 0 : MF_GRAYED), 3,
                L"全部启动规则");
    AppendMenuW(menu, MF_STRING | (g_state.online ? 0 : MF_GRAYED), 4,
                L"全部停止规则");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, 5, L"退出");

    GetCursorPos(&pt);
    SetForegroundWindow(g_owner);
    command = (UINT)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                   pt.x, pt.y, 0, g_owner, NULL);
    DestroyMenu(menu);
    PostMessageW(g_owner, WM_NULL, 0, 0);

    switch (command) {
    case 1:
        PostMessageW(g_owner, PF_WM_TRAY_TOGGLE, 0, 0);
        break;
    case 2:
        PostMessageW(g_owner, PF_WM_TRAY_CONNECT, 0, 0);
        break;
    case 3:
        PostMessageW(g_owner, PF_WM_TRAY_RULES_START, 0, 0);
        break;
    case 4:
        PostMessageW(g_owner, PF_WM_TRAY_RULES_STOP, 0, 0);
        break;
    case 5:
        PostMessageW(g_owner, PF_WM_TRAY_EXIT, 0, 0);
        break;
    default:
        break;
    }
}

/* 功能：写入或删除 HKCU Run 键中的开机自启项；成功返回 0。 */
int pf_tray_autostart_apply(int enabled)
{
    HKEY key = NULL;
    wchar_t exe[MAX_PATH];
    wchar_t value[MAX_PATH + 4];
    LONG rc;

    rc = RegOpenKeyExW(HKEY_CURRENT_USER, PF_TRAY_RUN_KEY, 0, KEY_SET_VALUE,
                       &key);
    if (rc != ERROR_SUCCESS) {
        pf_log_write(PF_LOG_WARN, "无法打开开机自启注册表键（错误 %ld）",
                     (long)rc);
        return -1;
    }
    if (enabled) {
        if (GetModuleFileNameW(NULL, exe, MAX_PATH) == 0) {
            RegCloseKey(key);
            return -1;
        }
        _snwprintf(value, MAX_PATH + 4, L"\"%ls\"", exe);
        value[MAX_PATH + 3] = L'\0';
        rc = RegSetValueExW(key, PF_TRAY_RUN_VALUE, 0, REG_SZ,
                            (const BYTE *)value,
                            (DWORD)((wcslen(value) + 1) * sizeof(wchar_t)));
    } else {
        rc = RegDeleteValueW(key, PF_TRAY_RUN_VALUE);
        if (rc == ERROR_FILE_NOT_FOUND)
            rc = ERROR_SUCCESS;
    }
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS) {
        pf_log_write(PF_LOG_WARN, "更新开机自启注册表失败（错误 %ld）",
                     (long)rc);
        return -1;
    }
    pf_log_write(PF_LOG_INFO, enabled ? "已写入开机自启注册表" : "已移除开机自启注册表");
    return 0;
}
