#include "ui_main.h"

#include "ui_controls.h"
#include "ui_sync.h"
#include "ui_theme.h"
#include "ui_tray.h"

#include "app.h"
#include "ui_sftp.h"
#include <commctrl.h>
#include "log.h"
#include "terminal.h"
#include "terminal_highlight.h"
#include "util.h"

#include <commdlg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#include <windowsx.h>

#define PF_UI_LOG_LINES 2000
#define PF_UI_SPARK_POINTS 40
#define PF_UI_TIMER_POLL 1
#define PF_UI_RULE_CLASS L"PortFwdRuleDialog"
#define PF_UI_TOAST_CLASS L"PortFwdToastWindow"
#define PF_UI_MENU_CLASS L"PortFwdMenuWindow"
#define PF_UI_CLOSE_CLASS L"PortFwdCloseWindow"
#define PF_UI_HOST_CLASS L"PortFwdHostPopup"

typedef enum {
    HIT_NONE = 0,
    HIT_HOST,
    HIT_PORT,
    HIT_KEY,
    HIT_PASS,
    HIT_AUTH_KEY,
    HIT_AUTH_PASS,
    HIT_BROWSE,
    HIT_EYE,
    HIT_CONNECT,
    HIT_PAGE_SETTINGS,
    HIT_SET_AUTOSTART,
    HIT_SET_MINIMIZE,
    HIT_SET_RECONNECT,
    HIT_SET_THEME0,
    HIT_SET_THEME1,
    HIT_SET_THEME2,
    HIT_PAGE_FORWARD,
    HIT_RULE_TAB_FORWARD,
    HIT_RULE_TAB_LOCAL,
    HIT_RULE_TAB_SOCKS,
    HIT_RULE_TAB_TERM,
    HIT_PAGE_SFTP,
    HIT_PAGE_LOGS,
    HIT_PAGE_SOCKS_SERVER,
    HIT_SOCKS_EXIT_SSH,
    HIT_SOCKS_EXIT_DIRECT,
    HIT_SOCKS_AUTH,
    HIT_SOCKS_ENABLE,
    HIT_SOCKS_APPLY,
    HIT_SOCKS_FIELD_BIND,
    HIT_SOCKS_FIELD_PORT,
    HIT_SOCKS_FIELD_USER,
    HIT_SOCKS_FIELD_PASS,
    HIT_SOCKS_FIELD_ALLOW,
    HIT_RULE_ADD,
    HIT_RULE_ADD_EMPTY,
    HIT_RULE_TOGGLE,
    HIT_RULE_DELETE,
    HIT_HERO_START,
    HIT_HERO_STOP,
    HIT_LOG_FILTER,
    HIT_LOG_AUTOSCROLL,
    HIT_LOG_CLEAR,
    HIT_LOG_COPY,
    HIT_TERM_CMD,
    HIT_TERM_CONNECTION,
    HIT_TERM_FONT,
    HIT_TERM_HIGHLIGHT,
    HIT_TERM_SCHEME,
    HIT_TERM_INIT_COLORS,
    HIT_HOST_DROPDOWN
} pf_hit_id;

typedef struct {
    RECT rc;
    pf_hit_id id;
    int index; /* rule row for HIT_RULE_*; -1 otherwise */
} pf_hit;

enum {
    FIELD_NONE = 0,
    FIELD_HOST,
    FIELD_PORT,
    FIELD_KEY,
    FIELD_PASSWORD,
    FIELD_COUNT
};

typedef struct {
    RECT client;
    RECT status;
    RECT workspace;
    RECT rail;
    RECT stage;
    RECT page_tabs;
    RECT rail_card1;
    RECT rail_foot;
    RECT rail_theme;
    RECT session_details;
    RECT hero;
    RECT hero_id;
    RECT hero_stats;
    RECT hero_actions;
    RECT hero_start;
    RECT hero_stop;
    int hero_stacked;
    RECT rules;
    RECT rules_head;
    RECT rules_body;
    RECT rules_foot;
    RECT rules_add;
    RECT console;
    RECT console_head;
    RECT console_body;
} pf_ui_layout;

static HWND g_window;
static pf_ui_layout g_layout;
static wchar_t *g_log[PF_UI_LOG_LINES];
static int g_log_level[PF_UI_LOG_LINES];
static unsigned g_log_head;
static unsigned g_log_count;

/* P5 log view state. Offset counts matching lines skipped from the newest,
   so a paused view keeps its content while lines keep arriving. */
enum {
    LOG_FILTER_ALL = 0,
    LOG_FILTER_CONN,
    LOG_FILTER_RULE,
    LOG_FILTER_ERROR
};
static int g_log_filter;
static int g_log_autoscroll = 1;
static int g_log_offset;
static unsigned g_log_matches[PF_UI_LOG_LINES];
/* Filtered index of g_log, rebuilt only when the log or filter changed. */
static unsigned g_log_match_count;
static int g_log_matches_dirty = 1;

/* VT terminal state is owned and mutated only by the GUI thread. */
static int g_terminal_focus;
static int g_terminal_shell_requested;
static pf_terminal *g_terminal;
static int g_term_cursor_on;
static WCHAR g_term_high_surrogate;
static int g_term_scroll;
static int g_term_visible;
static RECT g_term_scroll_track, g_term_scroll_thumb;
static int g_term_scroll_drag, g_term_scroll_grab;
static int g_term_selecting, g_term_selected;
static int g_term_anchor_row, g_term_anchor_col, g_term_end_row, g_term_end_col;
static RECT g_term_view_rect;
static int g_term_cell_w = 8, g_term_cell_h = 18;
static unsigned g_term_cols;
static unsigned g_term_rows;
static int g_term_font_px = 12;
static wchar_t g_term_font_name[LF_FACESIZE] = L"Consolas";
static HFONT g_term_font;
static int g_term_highlight = 1;
static int g_term_scheme;
static int g_term_resize_pending;
static ULONGLONG g_term_resize_at;

/* P5 throughput sampling, 1 Hz. */
static unsigned long long g_rate_last_bytes;
static ULONGLONG g_rate_last_ms;
static unsigned g_rate_bps;
static unsigned g_rate_spark[PF_UI_SPARK_POINTS];
static int g_clock_minute = -1;

/* P6 tray / exit state. */
static UINT g_taskbar_msg;
static int g_tray_autostart_synced;
static int g_quit_forced;
static int g_fatal_shown;

/* P3 interaction state. Text is kept as UTF-16 while editing and converted at
   the app boundary. */
static pf_app_snapshot g_snap;
static int g_snap_loaded;
static wchar_t g_host[256];
static wchar_t g_port[8];
static wchar_t g_key[1024];
static wchar_t g_password[512];
static int g_focus;
static int g_caret[FIELD_COUNT];
static int g_anchor[FIELD_COUNT];
static int g_field_scroll[FIELD_COUNT];
static RECT g_field_rect[FIELD_COUNT];
static int g_field_drag;
static WCHAR g_field_high_surrogate;
static ULONGLONG g_caret_reset_ms;
static int g_auth = PF_AUTH_KEY;
static int g_pass_visible;
static pf_hit_id g_hover = HIT_NONE;
static pf_hit_id g_pressed = HIT_NONE;
/* Keyboard focus for buttons. Tab walks the connection fields and then the
   buttons of the visible page. The ring is only drawn after the keyboard has
   been used to move the focus, the way native controls show key cues. */
static pf_hit_id g_kb_focus = HIT_NONE;
static int g_kb_focus_index = -1;
static int g_kb_cues;
static int g_caret_on = 1;
static unsigned g_tick;

/* The shell is painted by four child windows that only draw: rail, page,
   console and status. Each one repaints on its own instead of the whole
   client area. They answer HTTRANSPARENT, so all input still arrives at
   g_window with unmodified client coordinates. */
enum {
    PF_PANE_RAIL = 0,
    PF_PANE_PAGE,
    PF_PANE_STATUS,
    PF_PANE_COUNT
};

#define PF_PANE_CLASS L"PortFwdUiPane"
#define PF_HITS_PER_PANE 256

static HWND g_panes[PF_PANE_COUNT];
static RECT g_pane_rects[PF_PANE_COUNT];
static pf_hit g_hits[PF_PANE_COUNT][PF_HITS_PER_PANE];
static int g_hit_count[PF_PANE_COUNT];
/* A separate hit map keeps popup coordinates out of the main-window panes. */
static int g_hit_pane;

/* P4 rule page state. g_rule_seq_seen is the snapshot sequence observed when
   the last rule command was submitted; a newer sequence clears "applying". */
static int g_rule_tab;
static int g_last_rule_tab;
static int g_forward_dir; /* 0 = remote->local, 1 = local->remote */
static int g_rule_edit_index = -1;
static int g_rule_scroll;
static int g_rule_visible;
static RECT g_rule_scroll_track, g_rule_scroll_thumb;
static int g_rule_scroll_drag, g_rule_scroll_grab;
static int g_hover_index = -1;
static int g_row_hover = -1; /* full rule index under the cursor, -1 none */
static int g_click_index = -1;
static int g_rule_pending;
static unsigned g_rule_seq_seen;
static ULONGLONG g_rule_pending_ms;

/* Standalone SOCKS5 server page (g_rule_tab == 4). Fields use a simple
   append/backspace editor; they only hold addresses, ports and credentials. */
enum {
    SOCKS_FIELD_NONE = 0,
    SOCKS_FIELD_BIND,
    SOCKS_FIELD_PORT,
    SOCKS_FIELD_USER,
    SOCKS_FIELD_PASS,
    SOCKS_FIELD_ALLOW
};

static int g_socks_focus;
static wchar_t g_socks_bind[64];
static wchar_t g_socks_port[8];
static wchar_t g_socks_user[64];
static wchar_t g_socks_password[128];
static wchar_t g_socks_allow[512];
static int g_socks_exit;   /* 0 SSH tunnel, 1 direct */
static int g_socks_auth;   /* 0 none, 1 username/password */
static int g_socks_enabled;
static int g_socks_scroll;
static int g_socks_scroll_max;
static int g_socks_scroll_drag;
static int g_socks_scroll_grab;
static int g_socks_wheel_remainder;
static RECT g_socks_scroll_view;
static RECT g_socks_scroll_track, g_socks_scroll_thumb;
static RECT g_socks_field_content[SOCKS_FIELD_ALLOW + 1];

/* Read-only session details share the rail with the pinned theme picker. */
static int g_session_scroll, g_session_scroll_max;
static int g_session_scroll_drag, g_session_scroll_grab, g_session_focus;
static int g_session_wheel_remainder;
static RECT g_session_view, g_session_scroll_track, g_session_scroll_thumb;

/* Rule dialog state. */
static HWND g_rule_dialog;
static int g_rule_dialog_class;
static int g_rule_dialog_focus;
static int g_rule_dialog_hover;
static int g_rule_dialog_hover_index;
static int g_rule_dialog_pressed;
static wchar_t g_rule_dlg_remote[8];
static wchar_t g_rule_dlg_local[8];
static wchar_t g_rule_dlg_target[256];
static int g_rule_dlg_caret[3];
static wchar_t g_rule_dlg_error[160];
static int g_rule_dlg_caret_on;
static pf_hit g_rule_dlg_hits[32];
static int g_rule_dlg_hit_count;

/* Delete-undo toast state. */
static HWND g_toast_window;
static int g_toast_class;
static wchar_t g_toast_text[200];
static int g_toast_has_undo;
static int g_toast_index;
static pf_rule g_toast_rule;
static int g_toast_enabled;
static int g_toast_hover;
static int g_toast_pressed;

/* Rule context menu state. -1 = nothing hovered. */
static HWND g_menu_window;
static int g_menu_class;
static int g_menu_row;
static int g_menu_hover;
static int g_menu_pressed;

/* Server address history dropdown. */
typedef struct {
    wchar_t host[256];
    unsigned short port;
    int auth_mode;
    wchar_t key_path[1024];
    int has_password;
} pf_host_history_entry;

static HWND g_host_popup;
static int g_host_popup_class;
static int g_host_popup_hover = -1;
static int g_host_popup_pressed = -1;
static pf_host_history_entry g_host_history[PF_CONFIG_MAX_HOSTS];
static int g_host_history_count;

static LRESULT CALLBACK toast_window_proc(HWND window, UINT message,
                                          WPARAM wparam, LPARAM lparam);
static LRESULT CALLBACK menu_window_proc(HWND window, UINT message,
                                         WPARAM wparam, LPARAM lparam);
static int ensure_popup_class(const wchar_t *name, WNDPROC proc, int *flag);
static void host_popup_hide(void);
static LRESULT CALLBACK pane_proc(HWND window, UINT message, WPARAM wparam,
                                  LPARAM lparam);
static int ui_log_copy(void);
static void free_log(void);
static void free_term(void);
static void terminal_schedule_resize(void);
static void terminal_choose_font(void);
static HFONT terminal_font_get(void);

/* 功能：设置矩形的左、上、右、下边界。 */
static void rect_set(RECT *rc, int left, int top, int right, int bottom)
{
    rc->left = left;
    rc->top = top;
    rc->right = right;
    rc->bottom = bottom;
}

/* 功能：将整数限制在指定的闭区间内。 */
static int clamp_int(int value, int low, int high)
{
    if (value < low)
        return low;
    if (value > high)
        return high;
    return value;
}

/* 功能：获取窗口所在显示器的工作区；窗口尚未创建时使用主显示器。 */
static void work_area_for(HWND window, RECT *work)
{
    MONITORINFO info;
    HMONITOR monitor;

    info.cbSize = sizeof(info);
    monitor = window != NULL
                  ? MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY)
                  : MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY);
    if (monitor != NULL && GetMonitorInfoW(monitor, &info)) {
        *work = info.rcWork;
        return;
    }
    rect_set(work, 0, 0, GetSystemMetrics(SM_CXSCREEN),
             GetSystemMetrics(SM_CYSCREEN));
}

/* 功能：按 DPI 计算默认窗口矩形，并将其居中且限制在主显示器工作区内。 */
void pf_ui_default_window_rect(UINT dpi, RECT *rc)
{
    RECT work;
    int width;
    int height;

    work_area_for(NULL, &work);
    if (dpi == 0)
        dpi = 96;
    width = MulDiv(1200, (int)dpi, 96);
    height = MulDiv(740, (int)dpi, 96);
    /* Small screens must still show the whole window; centring in the work
       area keeps the caption and status bar reachable. */
    if (width > work.right - work.left)
        width = work.right - work.left;
    if (height > work.bottom - work.top)
        height = work.bottom - work.top;
    rc->left = work.left + (work.right - work.left - width) / 2;
    rc->top = work.top + (work.bottom - work.top - height) / 2;
    rc->right = rc->left + width;
    rc->bottom = rc->top + height;
}

/* 功能：计算窗口最小拖动尺寸，并限制为所在显示器工作区可容纳的大小。 */
void pf_ui_min_track_size(HWND window, POINT *size)
{
    RECT work;
    int width = pf_ui_px(1000);
    int height = pf_ui_px(660);

    work_area_for(window, &work);
    if (width > work.right - work.left)
        width = work.right - work.left;
    if (height > work.bottom - work.top)
        height = work.bottom - work.top;
    size->x = width;
    size->y = height;
}

/* 功能：获取用于显示或隐藏的外壳窗口；Win32 版本返回主窗口，嵌入 MFC 时返回宿主框架。 */
static HWND shell_window(void)
{
    HWND root = GetAncestor(g_window, GA_ROOT);

    return root != NULL ? root : g_window;
}

/* 功能：创建仅用于绘制的各窗格；须先于实际子控件（SFTP 面板）创建，确保子控件在 Z 序上位于窗格上方。 */
static int create_panes(HWND parent)
{
    static const wchar_t *const titles[PF_PANE_COUNT] = {
        L"rail", L"page", L"status"};
    WNDCLASSEXW wc;
    HINSTANCE instance = GetModuleHandleW(NULL);

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = pane_proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = PF_PANE_CLASS;
    if (RegisterClassExW(&wc) == 0 &&
        GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return -1;

    for (int pane = 0; pane < PF_PANE_COUNT; pane++) {
        g_panes[pane] = CreateWindowExW(
            0, PF_PANE_CLASS, titles[pane],
            WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, 0, 0, 0,
            0, parent, NULL, instance, NULL);
        if (g_panes[pane] == NULL)
            return -1;
        SetWindowLongPtrW(g_panes[pane], GWLP_USERDATA, (LONG_PTR)pane);
        g_hit_count[pane] = 0;
    }
    return 0;
}

/* 功能：调整窗格的位置、大小和可见性，隐藏时清空其命中区域。 */
static void move_pane(int pane, const RECT *rc, int visible)
{
    int width = rc->right - rc->left;
    int height = rc->bottom - rc->top;

    if (g_panes[pane] == NULL)
        return;
    g_pane_rects[pane] = *rc;
    if (!visible)
        g_hit_count[pane] = 0;
    SetWindowPos(g_panes[pane], NULL, rc->left, rc->top,
                 width > 0 ? width : 0, height > 0 ? height : 0,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(g_panes[pane], visible ? SW_SHOWNA : SW_HIDE);
}

/* 功能：计算主窗口坐标系中的 SFTP 面板矩形；数值必须与 pf_ui_sftp_layout 对传入区域应用的布局一致。 */
static void sftp_panel_rect(RECT *rc)
{
    *rc = g_layout.stage;
    rc->top = g_layout.page_tabs.bottom + pf_ui_px(12);
    rc->left += pf_ui_px(16);
    rc->right -= pf_ui_px(16);
    rc->bottom -= pf_ui_px(16);
}

/* 功能：布局各自维护绘制和命中测试列表的窗格；原生 SFTP 控件仅占右侧标签页下方的正文区域。 */
static void layout_panes(void)
{
    RECT page = g_layout.stage;
    HRGN region = NULL;
    page.top = 0;
    move_pane(PF_PANE_RAIL, &g_layout.rail, 1);
    move_pane(PF_PANE_PAGE, &page, 1);
    move_pane(PF_PANE_STATUS, &g_layout.status, 1);
    if (g_rule_tab == 3) {
        RECT hole;
        sftp_panel_rect(&hole);
        OffsetRect(&hole, -page.left, -page.top);
        HRGN cut = CreateRectRgnIndirect(&hole);
        region = CreateRectRgn(0, 0, page.right - page.left, page.bottom - page.top);
        if (cut && region) CombineRgn(region, region, cut, RGN_DIFF);
        if (cut) DeleteObject(cut);
    }
    if (!SetWindowRgn(g_panes[PF_PANE_PAGE], region, TRUE) && region)
        DeleteObject(region);
    RECT area = g_layout.stage;
    area.top = g_layout.page_tabs.bottom + pf_ui_px(12);
    pf_ui_sftp_layout(g_window, area, g_rule_tab == 3);
}

/* 功能：使与主窗口坐标矩形 rc 相交的各窗格区域失效以触发重绘；NULL 表示所有窗格。 */
static void ui_invalidate(const RECT *rc)
{
    for (int pane = 0; pane < PF_PANE_COUNT; pane++) {
        RECT hit;
        RECT local;

        if (g_panes[pane] == NULL)
            continue;
        if (rc == NULL) {
            InvalidateRect(g_panes[pane], NULL, FALSE);
            continue;
        }
        if (!IntersectRect(&hit, rc, &g_pane_rects[pane]))
            continue;
        local.left = hit.left - g_pane_rects[pane].left;
        local.top = hit.top - g_pane_rects[pane].top;
        local.right = hit.right - g_pane_rects[pane].left;
        local.bottom = hit.bottom - g_pane_rects[pane].top;
        InvalidateRect(g_panes[pane], &local, FALSE);
    }
}

/* 功能：根据窗口尺寸和当前页面计算各界面区域布局，并更新子窗格位置。 */
static void layout_window(void)
{
    int rail_w;
    int status_h = pf_ui_px(24);
    int stage_pad = pf_ui_px(22);
    int gap = pf_ui_px(14);
    int topbar_h = pf_ui_px(48);
    int hero_h;
    int stage_left;
    int stage_right;
    int stage_top;
    int stage_bottom;
    int content_top;
    int content_bottom;
    int actions_w = pf_ui_px(104);
    int gap_x = pf_ui_px(14);
    int stats_w;
    int hero_inner;
    int hero_stacked;

    GetClientRect(g_window, &g_layout.client);
    rail_w = clamp_int(g_layout.client.right / 3, pf_ui_px(278), pf_ui_px(320));

    rect_set(&g_layout.status, 0, g_layout.client.bottom - status_h,
             g_layout.client.right, g_layout.client.bottom);
    rect_set(&g_layout.workspace, 0, 0, g_layout.client.right,
             g_layout.status.top);
    rect_set(&g_layout.page_tabs, rail_w, 0, g_layout.client.right, topbar_h);
    rect_set(&g_layout.rail, 0, 0, rail_w, g_layout.workspace.bottom);
    rect_set(&g_layout.stage, rail_w, topbar_h, g_layout.client.right,
             g_layout.workspace.bottom);

    stage_left = g_layout.stage.left + stage_pad;
    stage_right = g_layout.stage.right - stage_pad;
    stage_top = g_layout.page_tabs.bottom + stage_pad;
    stage_bottom = g_layout.stage.bottom - stage_pad;
    rect_set(&g_layout.rail_card1, pf_ui_px(10), pf_ui_px(12),
             rail_w - pf_ui_px(10), pf_ui_px(282));
    rect_set(&g_layout.rail_foot, pf_ui_px(22), pf_ui_px(286),
             rail_w - pf_ui_px(16), pf_ui_px(316));

    /* Theme picker pinned to the bottom-left corner of the rail. */
    rect_set(&g_layout.rail_theme, pf_ui_px(22),
             g_layout.rail.bottom - pf_ui_px(72), rail_w - pf_ui_px(16),
             g_layout.rail.bottom - pf_ui_px(16));

    rect_set(&g_layout.session_details, g_layout.rail_card1.left,
             g_layout.rail_foot.bottom + pf_ui_px(8), g_layout.rail_card1.right,
             g_layout.rail_theme.top - pf_ui_px(8));

    hero_inner = stage_right - stage_left - pf_ui_px(28);
    /* Below this width the single row cannot keep the endpoint line, the four
       stats and both buttons untruncated. */
    hero_stacked = hero_inner < pf_ui_px(740);
    hero_h = pf_ui_px(hero_stacked ? 184 : 148);
    g_layout.hero_stacked = hero_stacked;

    rect_set(&g_layout.hero, stage_left, stage_top, stage_right, stage_top + hero_h);
    rect_set(&g_layout.rules, stage_left, g_layout.hero.bottom + gap, stage_right, stage_bottom);

    content_top = g_layout.hero.top + pf_ui_px(14);
    content_bottom = g_layout.hero.bottom - pf_ui_px(14);
    if (hero_stacked) {
        /* Narrow window: identity and actions share the first row, stats
           span the full width beneath them (prototype <=1180 layout). */
        rect_set(&g_layout.hero_actions,
                 g_layout.hero.right - pf_ui_px(14) - pf_ui_px(200),
                 content_top + pf_ui_px(18), g_layout.hero.right - pf_ui_px(14),
                 content_top + pf_ui_px(47));
        rect_set(&g_layout.hero_start, g_layout.hero_actions.left,
                 g_layout.hero_actions.top,
                 g_layout.hero_actions.left + pf_ui_px(96),
                 g_layout.hero_actions.bottom);
        rect_set(&g_layout.hero_stop, g_layout.hero_start.right + pf_ui_px(8),
                 g_layout.hero_actions.top, g_layout.hero_actions.right,
                 g_layout.hero_actions.bottom);
        rect_set(&g_layout.hero_id, g_layout.hero.left + pf_ui_px(14),
                 content_top, g_layout.hero_actions.left - gap_x,
                 content_top + pf_ui_px(86));
        rect_set(&g_layout.hero_stats, g_layout.hero.left + pf_ui_px(14),
                 content_top + pf_ui_px(94), g_layout.hero.right - pf_ui_px(14),
                 content_bottom);
    } else {
        stats_w = hero_inner / 2;
        stats_w = clamp_int(stats_w, pf_ui_px(260), pf_ui_px(520));
        rect_set(&g_layout.hero_actions,
                 g_layout.hero.right - pf_ui_px(14) - actions_w, content_top,
                 g_layout.hero.right - pf_ui_px(14), content_bottom);
        rect_set(&g_layout.hero_stats,
                 g_layout.hero_actions.left - gap_x - stats_w, content_top,
                 g_layout.hero_actions.left - gap_x, content_bottom);
        rect_set(&g_layout.hero_id, g_layout.hero.left + pf_ui_px(14),
                 content_top, g_layout.hero_stats.left - gap_x, content_bottom);
        rect_set(&g_layout.hero_start, g_layout.hero_actions.left,
                 content_top + pf_ui_px(1), g_layout.hero_actions.right,
                 content_top + pf_ui_px(30));
        rect_set(&g_layout.hero_stop, g_layout.hero_actions.left,
                 content_top + pf_ui_px(36), g_layout.hero_actions.right,
                 content_top + pf_ui_px(65));
    }

    if (g_rule_tab == 2 || g_rule_tab == 3 || g_rule_tab == 4 ||
        g_rule_tab == 5 || g_rule_tab == 6)
        rect_set(&g_layout.rules, stage_left, stage_top, stage_right, stage_bottom);
    if (g_rule_tab == 5)
        g_layout.console = g_layout.rules;
    rect_set(&g_layout.rules_head, g_layout.rules.left, g_layout.rules.top,
             g_layout.rules.right, g_layout.rules.top + pf_ui_px(44));
    rect_set(&g_layout.rules_body, g_layout.rules.left, g_layout.rules_head.bottom,
             g_layout.rules.right, g_layout.rules.bottom - pf_ui_px(28));
    rect_set(&g_layout.rules_foot, g_layout.rules.left,
             g_layout.rules.bottom - pf_ui_px(28), g_layout.rules.right,
             g_layout.rules.bottom);
    rect_set(&g_layout.rules_add,
             g_layout.rules_head.right - pf_ui_px(13) - pf_ui_px(104),
             g_layout.rules_head.top + pf_ui_px(7),
             g_layout.rules_head.right - pf_ui_px(13),
             g_layout.rules_head.top + pf_ui_px(37));
    if (g_rule_tab != 5) SetRectEmpty(&g_layout.console);
    g_layout.console_head = g_layout.console;
    if (g_rule_tab == 5)
        g_layout.console_head.bottom = g_layout.console.top +
            pf_ui_px(g_layout.console.right - g_layout.console.left < pf_ui_px(520) ? 104 : 44);
    g_layout.console_body = g_layout.console;
    g_layout.console_body.top = g_layout.console_head.bottom;

    layout_panes();
}

/* 功能：绘制卡片标题行和右侧状态徽章。 */
static void draw_card_header(HDC dc, RECT card, const wchar_t *title,
                             const wchar_t *badge, pf_badge_kind kind,
                             int badge_w)
{
    RECT rc;
    RECT badge_rc;

    rect_set(&rc, card.left + pf_ui_px(12), card.top + pf_ui_px(12),
             card.right - pf_ui_px(12), card.top + pf_ui_px(40));
    rect_set(&badge_rc, rc.right - pf_ui_px(badge_w), rc.top + pf_ui_px(2),
             rc.right, rc.bottom - pf_ui_px(2));
    rc.right = badge_rc.left - pf_ui_px(8);
    pf_ui_text(dc, pf_theme_cur.body_semi, pf_theme_cur.text, title, rc,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    pf_ui_badge(dc, badge_rc, badge, kind);
}

/* 功能：绘制字段标签及其右侧可选提示文字。 */
static void draw_field_label(HDC dc, int x, int y, int right,
                             const wchar_t *label, const wchar_t *hint,
                             COLORREF hint_color)
{
    RECT rc;

    rect_set(&rc, x, y, right, y + pf_ui_px(15));
    pf_ui_text(dc, pf_theme_cur.connection_label, pf_theme_cur.faint, label, rc,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    if (hint != NULL) {
        rc.left += pf_ui_text_width(dc, pf_theme_cur.connection_label, label) + pf_ui_px(8);
        if (rc.left < rc.right)
            pf_ui_text(dc, pf_theme_cur.mono_small, hint_color, hint, rc,
                       DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                       DT_NOPREFIX);
    }
}

/* ------------------------------------------------------------------ */
/* P3 interaction helpers                                             */
/* ------------------------------------------------------------------ */

/* 功能：清空当前窗格的命中区域列表。 */
static void hit_reset(void)
{
    g_hit_count[g_hit_pane] = 0;
}

/* 功能：向当前窗格追加一个命中区域（行索引置为 -1）。 */
static void hit_add(pf_hit_id id, RECT rc)
{
    if (g_hit_count[g_hit_pane] >= PF_HITS_PER_PANE)
        return;
    g_hits[g_hit_pane][g_hit_count[g_hit_pane]].rc = rc;
    g_hits[g_hit_pane][g_hit_count[g_hit_pane]].id = id;
    g_hits[g_hit_pane][g_hit_count[g_hit_pane]].index = -1;
    g_hit_count[g_hit_pane]++;
}

/* 功能：向当前窗格追加带规则行索引的命中区域。 */
static void hit_add_row(pf_hit_id id, RECT rc, int index)
{
    if (g_hit_count[g_hit_pane] >= PF_HITS_PER_PANE)
        return;
    g_hits[g_hit_pane][g_hit_count[g_hit_pane]].rc = rc;
    g_hits[g_hit_pane][g_hit_count[g_hit_pane]].id = id;
    g_hits[g_hit_pane][g_hit_count[g_hit_pane]].index = index;
    g_hit_count[g_hit_pane]++;
}

/* 功能：仅当命中区域与裁剪区相交时，按可见部分添加命中区域。 */
static void hit_add_clipped(pf_hit_id id, RECT rc, const RECT *clip)
{
    RECT visible;
    if (clip != NULL && IntersectRect(&visible, &rc, clip))
        hit_add(id, visible);
}

/* 功能：从后往前查找包含坐标的命中区域，返回其 id 并输出行索引。 */
static pf_hit_id hit_find_ex(int x, int y, int *index)
{
    POINT pt = {x, y};

    for (int pane = 0; pane < PF_PANE_COUNT; pane++) {
        for (int i = g_hit_count[pane] - 1; i >= 0; i--) {
            if (x >= g_hits[pane][i].rc.left &&
                x < g_hits[pane][i].rc.right &&
                y >= g_hits[pane][i].rc.top &&
                y < g_hits[pane][i].rc.bottom) {
                if (index != NULL)
                    *index = g_hits[pane][i].index;
                return g_hits[pane][i].id;
            }
        }
    }
    if (index != NULL)
        *index = -1;
    return HIT_NONE;
}

/* 功能：查找坐标处的命中 id，不关心行索引。 */
static pf_hit_id hit_find(int x, int y)
{
    return hit_find_ex(x, y, NULL);
}

/* ------------------------------------------------------------------ */
/* keyboard focus                                                     */
/* ------------------------------------------------------------------ */

enum { KB_MAX_STOPS = 96 };

/* 功能：判断可点击控件是否参与按钮的 Tab 焦点顺序；文本输入框由独立的 g_focus 管理。 */
static int kb_hit_is_stop(pf_hit_id id)
{
    switch (id) {
    case HIT_AUTH_KEY:
    case HIT_AUTH_PASS:
    case HIT_BROWSE:
    case HIT_EYE:
    case HIT_CONNECT:
    case HIT_SET_AUTOSTART:
    case HIT_SET_MINIMIZE:
    case HIT_SET_RECONNECT:
    case HIT_SET_THEME0:
    case HIT_SET_THEME1:
    case HIT_SET_THEME2:
    case HIT_PAGE_FORWARD:
    case HIT_PAGE_SETTINGS:
    case HIT_PAGE_SFTP:
    case HIT_PAGE_LOGS:
    case HIT_PAGE_SOCKS_SERVER:
    case HIT_RULE_TAB_FORWARD:
    case HIT_RULE_TAB_LOCAL:
    case HIT_RULE_TAB_SOCKS:
    case HIT_RULE_TAB_TERM:
    case HIT_RULE_ADD:
    case HIT_RULE_ADD_EMPTY:
    case HIT_RULE_TOGGLE:
    case HIT_RULE_DELETE:
    case HIT_HERO_START:
    case HIT_HERO_STOP:
    case HIT_LOG_FILTER:
    case HIT_LOG_AUTOSCROLL:
    case HIT_LOG_CLEAR:
    case HIT_LOG_COPY:
    case HIT_TERM_CONNECTION:
    case HIT_TERM_FONT:
    case HIT_TERM_HIGHLIGHT:
    case HIT_TERM_SCHEME:
    case HIT_TERM_INIT_COLORS:
    case HIT_SOCKS_EXIT_SSH:
    case HIT_SOCKS_EXIT_DIRECT:
    case HIT_SOCKS_AUTH:
    case HIT_SOCKS_ENABLE:
    case HIT_SOCKS_APPLY:
        return 1;
    default:
        return 0;
    }
}

/* 功能：按绘制顺序收集可聚焦命中项；规则操作、日志筛选等共用 id 的控件以索引区分，
   同 id 且同索引的重复命中项只保留一次。 */
static int kb_stops(pf_hit *out)
{
    int n = 0;

    for (int pane = 0; pane < PF_PANE_COUNT; pane++) {
        for (int i = 0; i < g_hit_count[pane] && n < KB_MAX_STOPS; i++) {
            int dup = 0;

            if (!kb_hit_is_stop(g_hits[pane][i].id))
                continue;
            for (int k = 0; k < n; k++) {
                if (out[k].id == g_hits[pane][i].id &&
                    out[k].index == g_hits[pane][i].index) {
                    dup = 1;
                    break;
                }
            }
            if (!dup)
                out[n++] = g_hits[pane][i];
        }
    }
    return n;
}

/* 功能：在焦点项列表中查找当前键盘焦点的位置，找不到返回 -1。 */
static int kb_focus_locate(const pf_hit *stops, int n)
{
    for (int i = 0; i < n; i++) {
        if (stops[i].id == g_kb_focus && stops[i].index == g_kb_focus_index)
            return i;
    }
    return -1;
}

/* 功能：把键盘焦点环移到下一个（dir>0）或上一个按钮；页面没有按钮时返回 0。 */
static int kb_focus_step(int dir)
{
    pf_hit stops[KB_MAX_STOPS];
    int n = kb_stops(stops);
    int cur;

    if (n == 0) {
        g_kb_focus = HIT_NONE;
        g_kb_focus_index = -1;
        return 0;
    }
    cur = kb_focus_locate(stops, n);
    if (cur < 0)
        cur = dir > 0 ? n - 1 : 0;
    cur = (cur + dir + n) % n;
    g_kb_focus = stops[cur].id;
    g_kb_focus_index = stops[cur].index;
    g_kb_cues = 1;
    return 1;
}

/* 功能：焦点从输入框进入按钮区时，直接定位第一个（dir>0）或最后一个按钮。 */
static int kb_focus_enter(int dir)
{
    pf_hit stops[KB_MAX_STOPS];
    int n = kb_stops(stops);
    int pick;

    if (n == 0) {
        g_kb_focus = HIT_NONE;
        g_kb_focus_index = -1;
        return 0;
    }
    pick = dir > 0 ? 0 : n - 1;
    g_kb_focus = stops[pick].id;
    g_kb_focus_index = stops[pick].index;
    g_kb_cues = 1;
    return 1;
}

/* 功能：判断当前是否应显示键盘焦点环（已用键盘导航且没有其他输入焦点）。 */
static int kb_focus_visible(void)
{
    return g_kb_cues && g_kb_focus != HIT_NONE && g_focus == FIELD_NONE &&
           !g_terminal_focus && !g_session_focus &&
           g_socks_focus == SOCKS_FIELD_NONE;
}

/* 功能：在指定窗格的新命中表中查找焦点控件的矩形，找到返回 1。 */
static int kb_focus_rect(int pane, RECT *rc)
{
    for (int i = 0; i < g_hit_count[pane]; i++) {
        if (g_hits[pane][i].id == g_kb_focus &&
            g_hits[pane][i].index == g_kb_focus_index) {
            *rc = g_hits[pane][i].rc;
            return 1;
        }
    }
    return 0;
}

/* 功能：只重绘指定控件的矩形，避免移动焦点环时重绘整个界面。 */
static void kb_invalidate_hit(pf_hit_id id, int index)
{
    if (id == HIT_NONE)
        return;
    for (int pane = 0; pane < PF_PANE_COUNT; pane++) {
        for (int i = 0; i < g_hit_count[pane]; i++) {
            if (g_hits[pane][i].id == id && g_hits[pane][i].index == index) {
                ui_invalidate(&g_hits[pane][i].rc);
                return;
            }
        }
    }
}

/* 功能：判断命中 id 是否为连接信息输入字段。 */
static int hit_is_field(pf_hit_id id)
{
    return id == HIT_HOST || id == HIT_PORT || id == HIT_KEY || id == HIT_PASS;
}

/* 功能：把命中 id 转换为连接字段编号，非字段返回 FIELD_NONE。 */
static int hit_to_field(pf_hit_id id)
{
    switch (id) {
    case HIT_HOST:
        return FIELD_HOST;
    case HIT_PORT:
        return FIELD_PORT;
    case HIT_KEY:
        return FIELD_KEY;
    case HIT_PASS:
        return FIELD_PASSWORD;
    default:
        return FIELD_NONE;
    }
}

/* 功能：返回连接字段对应的可编辑文本缓冲区。 */
static wchar_t *field_text(int field)
{
    switch (field) {
    case FIELD_HOST:
        return g_host;
    case FIELD_PORT:
        return g_port;
    case FIELD_KEY:
        return g_key;
    case FIELD_PASSWORD:
        return g_password;
    default:
        return NULL;
    }
}

/* 功能：把字段的选中内容（无选区时为全文）复制到剪贴板，成功返回 1；
   仅响应用户明确的复制操作，不得将字段值写入日志。 */
static int ui_copy_field(int field)
{
    const wchar_t *text = field_text(field);
    int start = g_anchor[field] < g_caret[field] ? g_anchor[field] : g_caret[field];
    int end = g_anchor[field] > g_caret[field] ? g_anchor[field] : g_caret[field];
    int copied = 0;
    SIZE_T bytes;
    HGLOBAL memory;
    void *buffer;
    if (text == NULL || text[0] == L'\0')
        return 0;
    if (start == end) {
        start = 0;
        end = (int)wcslen(text);
    }
    bytes = (SIZE_T)(end - start + 1) * sizeof(wchar_t);
    memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (memory == NULL)
        return 0;
    buffer = GlobalLock(memory);
    if (buffer == NULL) {
        GlobalFree(memory);
        return 0;
    }
    memcpy(buffer, text + start, bytes - sizeof(wchar_t));
    ((wchar_t *)buffer)[end - start] = L'\0';
    GlobalUnlock(memory);
    if (OpenClipboard(g_window)) {
        if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory)) {
            memory = NULL; /* Ownership transferred to Windows. */
            copied = 1;
        }
        CloseClipboard();
    }
    if (memory != NULL) {
        buffer = GlobalLock(memory);
        if (buffer != NULL) {
            SecureZeroMemory(buffer, bytes);
            GlobalUnlock(memory);
        }
        GlobalFree(memory);
        MessageBeep(MB_ICONWARNING);
    }
    return copied;
}

/* 功能：返回连接字段缓冲区的容量（字符数）。 */
static size_t field_capacity(int field)
{
    switch (field) {
    case FIELD_HOST:
        return sizeof(g_host) / sizeof(g_host[0]);
    case FIELD_PORT:
        return sizeof(g_port) / sizeof(g_port[0]);
    case FIELD_KEY:
        return sizeof(g_key) / sizeof(g_key[0]);
    case FIELD_PASSWORD:
        return sizeof(g_password) / sizeof(g_password[0]);
    default:
        return 0;
    }
}

/* 功能：重置光标闪烁状态并使连接输入区域重绘。 */
static void field_reset_blink(void)
{
    g_caret_on = 1;
    g_caret_reset_ms = GetTickCount64();
    g_field_high_surrogate = 0;
    InvalidateRect(g_window, &g_layout.rail_card1, FALSE);
}

/* 功能：把光标和选区移到字段末尾，并复位水平滚动。 */
static void field_caret_to_end(int field)
{
    wchar_t *text = field_text(field);

    if (text != NULL) {
        g_anchor[field] = g_caret[field] = (int)wcslen(text);
        g_field_scroll[field] = 0;
        field_reset_blink();
    }
}

/* 功能：返回光标前一个字符的位置，并跳过 UTF-16 代理对的一半。 */
static int field_prev(const wchar_t *text, int pos)
{
    if (pos > 0) {
        --pos;
        if (pos > 0 && text[pos] >= 0xDC00 && text[pos] <= 0xDFFF &&
            text[pos - 1] >= 0xD800 && text[pos - 1] <= 0xDBFF)
            --pos;
    }
    return pos;
}

/* 功能：返回光标后一个字符的位置，并跳过完整的 UTF-16 代理对。 */
static int field_next(const wchar_t *text, int pos)
{
    if (text[pos]) {
        if (text[pos] >= 0xD800 && text[pos] <= 0xDBFF &&
            text[pos + 1] >= 0xDC00 && text[pos + 1] <= 0xDFFF)
            ++pos;
        ++pos;
    }
    return pos;
}

/* 功能：先完整校验插入内容，再替换字段中的当前选区；成功返回 1。 */
static int field_replace(int field, const wchar_t *insert, size_t count)
{
    wchar_t *text = field_text(field);
    int start = g_anchor[field] < g_caret[field] ? g_anchor[field] : g_caret[field];
    int end = g_anchor[field] > g_caret[field] ? g_anchor[field] : g_caret[field];
    size_t length = wcslen(text);
    if (length - (size_t)(end - start) + count >= field_capacity(field))
        return 0;
    for (size_t i = 0; i < count; ++i) {
        wchar_t ch = insert[i];
        if (ch < 0x20 || (ch >= 0x7F && ch <= 0x9F) ||
            ch == 0x2028 || ch == 0x2029 ||
            (field == FIELD_PORT && (ch < L'0' || ch > L'9')))
            return 0;
        if (ch >= 0xD800 && ch <= 0xDBFF) {
            if (++i >= count || insert[i] < 0xDC00 || insert[i] > 0xDFFF)
                return 0;
        } else if (ch >= 0xDC00 && ch <= 0xDFFF) {
            return 0;
        }
    }
    memmove(text + start + count, text + end,
            (length - (size_t)end + 1) * sizeof(wchar_t));
    if (count) memcpy(text + start, insert, count * sizeof(wchar_t));
    g_anchor[field] = g_caret[field] = start + (int)count;
    if (field == FIELD_PASSWORD) {
        size_t new_length = wcslen(text);
        SecureZeroMemory(text + new_length + 1,
            (field_capacity(field) - new_length - 1) * sizeof(wchar_t));
    }
    field_reset_blink();
    return 1;
}

/* 功能：从剪贴板读取 Unicode 文本并粘贴到字段，超长或非法时提示。 */
static void ui_paste_field(int field)
{
    /* No unbounded scans, truncation, or clipboard access outside user gestures. */
    wchar_t paste[1024];
    size_t count = 0;
    int valid = 0;
    if (!OpenClipboard(g_window)) return;
    {
        HGLOBAL memory = GetClipboardData(CF_UNICODETEXT);
        SIZE_T bytes = memory ? GlobalSize(memory) : 0;
        if (bytes >= sizeof(wchar_t) && bytes <= 64 * 1024 &&
            bytes % sizeof(wchar_t) == 0) {
            const wchar_t *source = GlobalLock(memory);
            if (source) {
                size_t limit = bytes / sizeof(wchar_t);
                while (count < limit && count < field_capacity(field) && source[count])
                    ++count;
                if (count < limit && count < field_capacity(field) && !source[count]) {
                    memcpy(paste, source, count * sizeof(wchar_t));
                    valid = 1;
                }
                GlobalUnlock(memory);
            }
        }
    }
    CloseClipboard();
    if (!valid || (count && !field_replace(field, paste, count)))
        MessageBeep(MB_ICONWARNING);
    SecureZeroMemory(paste, sizeof(paste));
}

/* 功能：全选字段内容。 */
static void ui_select_all(int field)
{
    g_anchor[field] = 0;
    g_caret[field] = (int)wcslen(field_text(field));
    field_reset_blink();
}

/* 功能：剪切字段选区：先复制到剪贴板，再删除选中内容。 */
static void ui_cut_field(int field)
{
    if (ui_copy_field(field)) {
        if (g_anchor[field] == g_caret[field]) {
            g_anchor[field] = 0;
            g_caret[field] = (int)wcslen(field_text(field));
        }
        field_replace(field, L"", 0);
    }
}

/* 功能：把端口文本解析为 1–65535 的端口号，非法返回 0。 */
static unsigned parse_port(void)
{
    unsigned long value = wcstoul(g_port, NULL, 10);

    if (value == 0 || value > 65535)
        return 0;
    return (unsigned)value;
}

/* 功能：返回 SOCKS 页面字段对应的可编辑文本缓冲区。 */
static wchar_t *socks_field_buffer(int field)
{
    switch (field) {
    case SOCKS_FIELD_BIND:
        return g_socks_bind;
    case SOCKS_FIELD_PORT:
        return g_socks_port;
    case SOCKS_FIELD_USER:
        return g_socks_user;
    case SOCKS_FIELD_PASS:
        return g_socks_password;
    case SOCKS_FIELD_ALLOW:
        return g_socks_allow;
    default:
        return NULL;
    }
}

/* 功能：返回 SOCKS 页面字段缓冲区的容量（字符数）。 */
static size_t socks_field_capacity(int field)
{
    switch (field) {
    case SOCKS_FIELD_BIND:
        return sizeof(g_socks_bind) / sizeof(g_socks_bind[0]);
    case SOCKS_FIELD_PORT:
        return sizeof(g_socks_port) / sizeof(g_socks_port[0]);
    case SOCKS_FIELD_USER:
        return sizeof(g_socks_user) / sizeof(g_socks_user[0]);
    case SOCKS_FIELD_PASS:
        return sizeof(g_socks_password) / sizeof(g_socks_password[0]);
    case SOCKS_FIELD_ALLOW:
        return sizeof(g_socks_allow) / sizeof(g_socks_allow[0]);
    default:
        return 0;
    }
}

/* 功能：把 SOCKS 页面命中 id 映射为字段编号。 */
static int socks_field_from_hit(pf_hit_id id)
{
    switch (id) {
    case HIT_SOCKS_FIELD_BIND:
        return SOCKS_FIELD_BIND;
    case HIT_SOCKS_FIELD_PORT:
        return SOCKS_FIELD_PORT;
    case HIT_SOCKS_FIELD_USER:
        return SOCKS_FIELD_USER;
    case HIT_SOCKS_FIELD_PASS:
        return SOCKS_FIELD_PASS;
    case HIT_SOCKS_FIELD_ALLOW:
        return SOCKS_FIELD_ALLOW;
    default:
        return SOCKS_FIELD_NONE;
    }
}

/* 功能：聚焦 SOCKS 字段，并调整滚动位置使该字段可见、光标闪烁复位。 */
static void socks_focus_field(int field)
{
    /* Use the actual painted field geometry, including DPI rounding. */
    int view_h = g_socks_scroll_view.bottom - g_socks_scroll_view.top;
    if (field > SOCKS_FIELD_NONE && field <= SOCKS_FIELD_ALLOW && view_h > 0) {
        RECT input = g_socks_field_content[field];
        int top = input.top - pf_ui_px(20);
        if (input.bottom > input.top) {
            if (input.bottom > g_socks_scroll + view_h)
                g_socks_scroll = input.bottom - view_h;
            if (top < g_socks_scroll)
                g_socks_scroll = top;
            g_socks_scroll = clamp_int(g_socks_scroll, 0, g_socks_scroll_max);
        }
    }
    g_socks_focus = field;
    field_reset_blink();
    InvalidateRect(g_window, &g_layout.rules, FALSE);
}

/* 功能：向当前 SOCKS 字段追加一个字符（端口字段仅接受数字）。 */
static void socks_edit_char(wchar_t ch)
{
    wchar_t *text = socks_field_buffer(g_socks_focus);
    size_t capacity = socks_field_capacity(g_socks_focus);
    size_t length;

    if (text == NULL || capacity == 0 || ch < 0x20)
        return;
    if (g_socks_focus == SOCKS_FIELD_PORT && (ch < L'0' || ch > L'9'))
        return;
    length = wcslen(text);
    if (length + 1 >= capacity)
        return;
    text[length] = ch;
    text[length + 1] = L'\0';
    socks_focus_field(g_socks_focus);
}

/* 功能：删除当前 SOCKS 字段的最后一个字符。 */
static void socks_edit_backspace(void)
{
    wchar_t *text = socks_field_buffer(g_socks_focus);
    size_t length;

    if (text == NULL)
        return;
    length = wcslen(text);
    if (length == 0)
        return;
    text[length - 1] = L'\0';
    socks_focus_field(g_socks_focus);
}

/* 功能：把剪贴板文本粘贴到当前 SOCKS 字段，按字段规则过滤并截断到容量上限。 */
static void socks_paste(void)
{
    wchar_t *text = socks_field_buffer(g_socks_focus);
    size_t capacity = socks_field_capacity(g_socks_focus);
    size_t length;
    HANDLE data;
    const wchar_t *clip;

    if (text == NULL || capacity == 0 || !OpenClipboard(g_window))
        return;
    data = GetClipboardData(CF_UNICODETEXT);
    clip = data != NULL ? (const wchar_t *)GlobalLock(data) : NULL;
    if (clip != NULL) {
        length = wcslen(text);
        for (size_t i = 0; clip[i] != L'\0' && length + 1 < capacity; i++) {
            wchar_t ch = clip[i];

            if (ch < 0x20)
                continue;
            if (g_socks_focus == SOCKS_FIELD_PORT &&
                (ch < L'0' || ch > L'9'))
                continue;
            text[length++] = ch;
        }
        text[length] = L'\0';
        GlobalUnlock(data);
        socks_focus_field(g_socks_focus);
    }
    CloseClipboard();
}

/* 功能：按固定顺序在 SOCKS 字段间切换焦点；未启用认证时跳过用户名和密码。 */
static void socks_focus_step(int step)
{
    static const int order[] = {
        SOCKS_FIELD_BIND, SOCKS_FIELD_PORT, SOCKS_FIELD_USER,
        SOCKS_FIELD_PASS, SOCKS_FIELD_ALLOW
    };
    int count = (int)(sizeof(order) / sizeof(order[0]));
    int index = step > 0 ? count - 1 : 0;

    for (int i = 0; i < count; i++) {
        if (order[i] == g_socks_focus) {
            index = i;
            break;
        }
    }
    do {
        index = (index + step + count) % count;
    } while (!g_socks_auth &&
             (order[index] == SOCKS_FIELD_USER || order[index] == SOCKS_FIELD_PASS));
    socks_focus_field(order[index]);
}

/* 功能：校验并应用 SOCKS5 服务配置；非法时提示并聚焦对应字段。 */
static void socks_page_apply(void)
{
    pf_socks_options options;
    wchar_t *end = NULL;
    unsigned long port = wcstoul(g_socks_port, &end, 10);

    if (end == g_socks_port || *end != L'\0' || port == 0 || port > 65535) {
        socks_focus_field(SOCKS_FIELD_PORT);
        MessageBeep(MB_ICONWARNING);
        return;
    }
    if (g_socks_auth && g_socks_user[0] == L'\0') {
        socks_focus_field(SOCKS_FIELD_USER);
        MessageBeep(MB_ICONWARNING);
        return;
    }
    if (g_socks_auth && g_socks_password[0] == L'\0') {
        socks_focus_field(SOCKS_FIELD_PASS);
        MessageBeep(MB_ICONWARNING);
        return;
    }

    memset(&options, 0, sizeof(options));
    options.enabled = g_socks_enabled ? 1 : 0;
    options.exit_mode = g_socks_exit;
    options.auth_mode = g_socks_auth;
    options.port = (unsigned short)port;
    if (pf_wide_to_utf8(g_socks_bind, options.bind,
                        sizeof(options.bind)) != 0)
        options.bind[0] = '\0';
    if (pf_wide_to_utf8(g_socks_user, options.username,
                        sizeof(options.username)) != 0)
        options.username[0] = '\0';
    if (pf_wide_to_utf8(g_socks_password, options.password,
                        sizeof(options.password)) != 0)
        options.password[0] = '\0';
    if (pf_wide_to_utf8(g_socks_allow, options.allow,
                        sizeof(options.allow)) != 0)
        options.allow[0] = '\0';
    if (options.bind[0] == '\0')
        snprintf(options.bind, sizeof(options.bind), "127.0.0.1");

    if (pf_app_socks_server_apply(&options) != 0)
        MessageBeep(MB_ICONWARNING);
    SecureZeroMemory(&options, sizeof(options));
    InvalidateRect(g_window, &g_layout.rules, FALSE);
}

/* 功能：从应用快照加载 SOCKS 页面各字段（含单独读取的密码）。 */
static void socks_page_load(void)
{
    if (pf_utf8_to_wide(g_snap.socks_server_bind, g_socks_bind,
                        sizeof(g_socks_bind) / sizeof(g_socks_bind[0])) != 0)
        g_socks_bind[0] = L'\0';
    if (g_socks_bind[0] == L'\0')
        wcscpy(g_socks_bind, L"127.0.0.1");
    _snwprintf(g_socks_port, 8, L"%u", (unsigned)g_snap.socks_server_port);
    g_socks_port[7] = L'\0';
    if (pf_utf8_to_wide(g_snap.socks_server_user, g_socks_user,
                        sizeof(g_socks_user) / sizeof(g_socks_user[0])) != 0)
        g_socks_user[0] = L'\0';
    if (pf_utf8_to_wide(g_snap.socks_server_allow, g_socks_allow,
                        sizeof(g_socks_allow) / sizeof(g_socks_allow[0])) != 0)
        g_socks_allow[0] = L'\0';
    g_socks_exit = g_snap.socks_server_exit == 1 ? 1 : 0;
    g_socks_auth = g_snap.socks_server_auth != 0 ? 1 : 0;
    g_socks_enabled = g_snap.socks_server_enabled != 0;
    g_socks_password[0] = L'\0';
    pf_app_get_socks_password(g_socks_password,
                              sizeof(g_socks_password) / sizeof(g_socks_password[0]));
}

/* 功能：把应用快照中的地址历史及其凭据同步为界面宽字符列表；变化时关闭已打开的下拉框。 */
static void host_history_update(const pf_app_snapshot *snap)
{
    int count = snap->host_history_count;
    int changed = 0;

    if (count < 0)
        count = 0;
    if (count > PF_CONFIG_MAX_HOSTS)
        count = PF_CONFIG_MAX_HOSTS;
    if (count != g_host_history_count)
        changed = 1;
    for (int i = 0; i < count; i++) {
        const pf_app_host *src = &snap->host_history[i];
        pf_host_history_entry *dst = &g_host_history[i];
        wchar_t host[256];

        if (pf_utf8_to_wide(src->host, host, 256) != 0)
            host[0] = L'\0';
        if (wcscmp(host, dst->host) != 0 || src->port != dst->port ||
            (int)src->auth_mode != dst->auth_mode ||
            wcscmp(src->key_path, dst->key_path) != 0 ||
            (src->has_password != 0) != (dst->has_password != 0))
            changed = 1;
        wcscpy(dst->host, host);
        dst->port = src->port;
        dst->auth_mode = (int)src->auth_mode;
        wcscpy(dst->key_path, src->key_path);
        dst->has_password = src->has_password != 0;
    }
    if (!changed)
        return;
    g_host_history_count = count;
    if (g_host_popup != NULL && IsWindowVisible(g_host_popup))
        host_popup_hide();
}

/* 功能：首次加载界面状态：连接信息、SOCKS 字段、主题以及终端字体与配色。 */
static void ui_ensure_loaded(void)
{
    if (g_snap_loaded)
        return;

    pf_app_get_snapshot(&g_snap);
    host_history_update(&g_snap);
    if (pf_utf8_to_wide(g_snap.host, g_host,
                        sizeof(g_host) / sizeof(g_host[0])) != 0)
        g_host[0] = L'\0';
    _snwprintf(g_port, 8, L"%u",
               (unsigned)(g_snap.port != 0 ? g_snap.port : 22));
    g_port[7] = L'\0';
    wcscpy(g_key, g_snap.key_path);
    g_auth = g_snap.auth_mode;
    g_password[0] = L'\0';
    pf_app_get_password(g_password,
                        sizeof(g_password) / sizeof(g_password[0]));
    socks_page_load();
    for (int i = FIELD_HOST; i < FIELD_COUNT; i++)
        field_caret_to_end(i);
    pf_theme_apply((pf_theme_kind)g_snap.theme);
    if (g_snap.terminal_font[0] != L'\0')
        wcsncpy(g_term_font_name, g_snap.terminal_font, LF_FACESIZE - 1);
    g_term_font_name[LF_FACESIZE - 1] = L'\0';
    g_term_font_px = g_snap.terminal_font_px >= 12 &&
                             g_snap.terminal_font_px <= 48
                         ? g_snap.terminal_font_px
                         : 12;
    g_term_highlight = g_snap.terminal_highlight != 0;
    g_term_scheme = g_snap.terminal_scheme == 1 ? 1 : 0;
    terminal_font_get();
    g_snap_loaded = 1;
}

/* 功能：界面准备：加载状态、计算布局并请求重绘（显示窗口前调用）。 */
void pf_ui_prepare(void)
{
    /* App state is ready now; do not change fonts or palette mid-paint. */
    ui_ensure_loaded();
    layout_window();
    InvalidateRect(g_window, NULL, FALSE);
}

/* 功能：把当前界面输入组装为应用层凭据结构（密码通过临时缓冲区传递）。 */
static void build_credentials(pf_app_credentials *creds, char *password,
                              size_t password_cb)
{
    memset(creds, 0, sizeof(*creds));
    if (pf_wide_to_utf8(g_host, creds->host, sizeof(creds->host)) != 0)
        creds->host[0] = '\0';
    creds->port = (unsigned short)parse_port();
    snprintf(creds->user, sizeof(creds->user), "%s",
             g_snap.user[0] != '\0' ? g_snap.user : "root");
    wcscpy(creds->key_path, g_key);
    creds->auth_mode = (pf_auth_mode)g_auth;
    password[0] = '\0';
    pf_wide_to_utf8(g_password, password, password_cb);
    creds->password = password[0] != '\0' ? password : NULL;
    creds->start_minimized = g_snap.start_minimized;
    creds->autostart = g_snap.autostart;
    creds->auto_reconnect = g_snap.auto_reconnect;
    creds->theme = g_snap.theme;
    wcscpy(creds->terminal_font, g_term_font_name);
    creds->terminal_font_px = g_term_font_px;
    creds->terminal_highlight = g_term_highlight;
    creds->terminal_scheme = g_term_scheme;
}

/* 功能：把当前设置提交给应用层保存，并擦除临时密码缓冲区。 */
static void ui_save_settings(void)
{
    pf_app_credentials creds;
    char password[512];

    build_credentials(&creds, password, sizeof(password));
    if (pf_app_save_config(&creds) != 0)
        pf_log_write(PF_LOG_WARN, "设置保存请求未能提交");
    SecureZeroMemory(password, sizeof(password));
}

/* 功能：校验连接输入后按目标（主会话 / 终端 / SFTP）提交连接请求。 */
static void ui_connect_session(int terminal)
{
    pf_app_credentials creds;
    char password[512];

    if (g_host[0] == L'\0') {
        pf_log_write(PF_LOG_WARN, "请输入服务器地址");
        g_focus = FIELD_HOST;
        InvalidateRect(g_window, &g_layout.rail_card1, FALSE);
        return;
    }
    if (parse_port() == 0) {
        pf_log_write(PF_LOG_WARN, "端口无效，应为 1–65535");
        g_focus = FIELD_PORT;
        InvalidateRect(g_window, &g_layout.rail_card1, FALSE);
        return;
    }
    if (g_auth == PF_AUTH_KEY && g_key[0] == L'\0') {
        pf_log_write(PF_LOG_WARN, "请选择私钥文件");
        g_focus = FIELD_KEY;
        InvalidateRect(g_window, &g_layout.rail_card1, FALSE);
        return;
    }
    if (g_auth == PF_AUTH_PASSWORD && g_password[0] == L'\0') {
        pf_log_write(PF_LOG_WARN, "请输入登录密码");
        g_focus = FIELD_PASSWORD;
        InvalidateRect(g_window, &g_layout.rail_card1, FALSE);
        return;
    }

    build_credentials(&creds, password, sizeof(password));
    if ((terminal == 2 ? pf_app_sftp_connect(&creds) : terminal ? pf_app_terminal_connect(&creds) : pf_app_connect(&creds)) != 0) {
        pf_log_write(PF_LOG_WARN, "连接请求未能提交（命令队列已满）");
    } else {
        if (terminal == 1) g_snap.terminal_state = PF_APP_CONNECTING;
        else if (!terminal) g_snap.state = PF_APP_CONNECTING;
    }
    SecureZeroMemory(password, sizeof(password));
}

/* 功能：终端页主按钮逻辑：未连接则连接，失败则先断开再重连，其他状态则断开。 */
static void ui_terminal_primary_action(void)
{
    if (g_snap.terminal_state == PF_APP_OFFLINE) {
        ui_connect_session(1);
    } else if (g_snap.terminal_state == PF_APP_FATAL) {
        if (pf_app_terminal_disconnect() == 0)
            ui_connect_session(1);
    } else if (g_snap.terminal_state != PF_APP_STOPPING) {
        if (pf_app_terminal_disconnect() == 0) {
            g_snap.terminal_state = PF_APP_STOPPING;
            g_snap.terminal_ready = 0;
        }
    }
}

/* 功能：主会话主按钮逻辑：按当前状态发起连接、重连或断开。 */
static void ui_primary_action(void)
{
    switch (g_snap.state) {
    case PF_APP_OFFLINE:
    case PF_APP_FATAL:
        if (g_snap.state == PF_APP_FATAL)
            pf_app_disconnect();
        else
            ui_connect_session(0);
        break;
    case PF_APP_ONLINE:
    case PF_APP_RETRYING:
        pf_app_disconnect();
        g_snap.state = PF_APP_STOPPING;
        break;
    default:
        break;
    }
}

/* 功能：返回会话状态对应的徽章文本。 */
static const wchar_t *state_badge_text(pf_app_state state)
{
    switch (state) {
    case PF_APP_CONNECTING:
    case PF_APP_STOPPING:
        return L"连接中";
    case PF_APP_ONLINE:
        return L"已连接";
    case PF_APP_RETRYING:
        return L"重试中";
    case PF_APP_FATAL:
        return L"连接失败";
    default:
        return L"未连接";
    }
}

/* 功能：返回会话状态对应的徽章样式（在线/忙碌/错误/空闲）。 */
static pf_badge_kind state_badge_kind(pf_app_state state)
{
    switch (state) {
    case PF_APP_ONLINE:
        return PF_BADGE_ON;
    case PF_APP_CONNECTING:
    case PF_APP_STOPPING:
    case PF_APP_RETRYING:
        return PF_BADGE_BUSY;
    case PF_APP_FATAL:
        return PF_BADGE_ERROR;
    default:
        return PF_BADGE_IDLE;
    }
}

/* 功能：判断状态是否视为已连接（在线或重试中）。 */
static int state_connected(pf_app_state state)
{
    return state == PF_APP_ONLINE || state == PF_APP_RETRYING;
}

/* 功能：把应用层的错误详情翻译为面向用户的中文提示。 */
static void ui_error_text(const pf_app_snapshot *snap, wchar_t *out,
                          size_t out_cch)
{
    const char *detail = snap->detail;

    if (strstr(detail, "host key") != NULL &&
        strstr(detail, "changed") != NULL) {
        _snwprintf(out, out_cch,
                   L"主机密钥已变更，已拒绝连接（不提供忽略）");
    } else if (strstr(detail, "cannot read private key file") != NULL) {
        _snwprintf(out, out_cch, L"无法读取私钥文件，请检查路径");
    } else if (strstr(detail, "cannot parse private key") != NULL) {
        _snwprintf(out, out_cch, L"无法解析私钥（不支持带口令的私钥）");
    } else if (strstr(detail, "public key rejected") != NULL) {
        _snwprintf(out, out_cch, L"服务器拒绝了该私钥（密钥错误或未授权）");
    } else if (strstr(detail, "authentication denied") != NULL) {
        if (snap->auth_mode == PF_AUTH_PASSWORD)
            _snwprintf(out, out_cch, L"密码错误：服务器拒绝了该密码");
        else
            _snwprintf(out, out_cch,
                       L"私钥认证被拒绝：服务器不接受该密钥");
    } else if (strstr(detail, "auth error") != NULL) {
        _snwprintf(out, out_cch, L"认证错误：服务器拒绝了认证请求");
    } else if (strstr(detail, "no password and no private key") != NULL) {
        _snwprintf(out, out_cch, L"未配置密码或私钥");
    } else if (strstr(detail, "forward") != NULL) {
        _snwprintf(out, out_cch,
                   L"远程端口绑定失败（可能已被占用或无权绑定）");
    } else if (strstr(detail, "known_hosts error") != NULL) {
        _snwprintf(out, out_cch, L"无法读取 known_hosts，主机密钥校验失败");
    } else if (strstr(detail, "connect failed") != NULL) {
        _snwprintf(out, out_cch, L"无法连接到服务器（网络不可达或端口被拒绝）");
    } else if (detail[0] != '\0') {
        _snwprintf(out, out_cch, L"连接失败：会话意外终止");
    } else {
        _snwprintf(out, out_cch, L"连接失败");
    }
    out[out_cch - 1] = L'\0';
    (void)detail;
}

/* 功能：把毫秒数格式化为 HH:MM:SS 文本。 */
static void ui_duration_text(unsigned long long ms, wchar_t *out, size_t cch)
{
    unsigned long long total = ms / 1000;

    _snwprintf(out, cch, L"%02llu:%02llu:%02llu", total / 3600,
               (total / 60) % 60, total % 60);
    out[cch - 1] = L'\0';
}

/* 功能：绘制密码显示/隐藏的眼睛按钮（闭眼时加一条斜线）。 */
static void draw_eye_button(HDC dc, RECT rc, int open, int hovered)
{
    int cx = (rc.left + rc.right) / 2;
    int cy = (rc.top + rc.bottom) / 2;
    int w = pf_ui_px(9);
    int h = pf_ui_px(5);
    HPEN pen;
    HGDIOBJ old_pen;
    HGDIOBJ old_brush;
    COLORREF color = open ? pf_theme_cur.lime : pf_theme_cur.muted;

    pf_ui_round(dc, rc, pf_theme_cur.radius_button,
                hovered ? pf_theme_cur.panel_2 : pf_theme_cur.bg_input,
                pf_theme_cur.line);
    pen = CreatePen(PS_SOLID, pf_ui_px(1), color);
    old_pen = SelectObject(dc, pen);
    old_brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    Ellipse(dc, cx - w, cy - h, cx + w, cy + h);
    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    DeleteObject(pen);

    {
        RECT pupil;

        pupil.left = cx - pf_ui_px(1);
        pupil.right = cx + pf_ui_px(1);
        pupil.top = cy - pf_ui_px(1);
        pupil.bottom = cy + pf_ui_px(1);
        pf_ui_fill(dc, &pupil, color);
    }
    if (!open) {
        pf_ui_line(dc, cx - w, cy + h, cx + w, cy - h, pf_theme_cur.faint);
    }
}

/* 功能：生成字段实际显示的 UTF-16 文本（密码隐藏时显示为圆点），供绘制、命中测试和滚动共用。 */
static void field_display(int field, wchar_t shown[1024])
{
    const wchar_t *text = field_text(field);
    size_t length = wcslen(text);
    if (field == FIELD_PASSWORD && !g_pass_visible) {
        for (size_t i = 0; i < length; ++i) shown[i] = L'\u2022';
        shown[length] = 0;
    } else {
        memcpy(shown, text, (length + 1) * sizeof(wchar_t));
    }
}

/* 功能：测量文本前 count 个字符的像素宽度。 */
static int field_width(HDC dc, const wchar_t *shown, int count)
{
    SIZE size = {0, 0};
    if (count) GetTextExtentPoint32W(dc, shown, count, &size);
    return size.cx;
}

/* 功能：返回服务器地址输入框右侧下拉箭头按钮的矩形。 */
static RECT host_dropdown_rect(RECT input)
{
    input.left = input.right - pf_ui_px(26);
    return input;
}

/* 功能：由输入框外框矩形计算文本绘制区域（左右内边距）；地址框右侧为下拉箭头留空。 */
static RECT field_text_rect(RECT input, int field)
{
    input.left += pf_ui_px(10);
    input.right -= (field == FIELD_HOST) ? pf_ui_px(26) : pf_ui_px(8);
    return input;
}

/* 功能：绘制服务器地址输入框右侧的下拉箭头。 */
static void draw_host_dropdown(HDC dc, RECT input, int hot)
{
    RECT rc = host_dropdown_rect(input);
    int cx = (rc.left + rc.right) / 2;
    int cy = (rc.top + rc.bottom) / 2;
    int w = pf_ui_px(4);
    int h = pf_ui_px(2);
    POINT pts[3];
    int saved = SaveDC(dc);
    HBRUSH brush;

    if (hot) {
        RECT hl = rc;
        InflateRect(&hl, -pf_ui_px(2), -pf_ui_px(4));
        pf_ui_round(dc, hl, pf_theme_cur.radius_button,
                    pf_theme_cur.panel_2, PF_COLOR_NONE);
    }
    pts[0].x = cx - w;
    pts[0].y = cy - h;
    pts[1].x = cx + w;
    pts[1].y = cy - h;
    pts[2].x = cx;
    pts[2].y = cy + h;
    brush = CreateSolidBrush(hot ? pf_theme_cur.text : pf_theme_cur.muted);
    if (brush != NULL) {
        HGDIOBJ old_brush = SelectObject(dc, brush);
        HGDIOBJ old_pen = SelectObject(dc, GetStockObject(NULL_PEN));
        Polygon(dc, pts, 3);
        SelectObject(dc, old_pen);
        SelectObject(dc, old_brush);
        DeleteObject(brush);
    }
    if (saved != 0)
        RestoreDC(dc, saved);
}

/* 功能：调整字段水平滚动偏移，使光标保持在可见范围内。 */
static void field_keep_visible(HDC dc, int field, const wchar_t *shown, RECT rc)
{
    int x = field_width(dc, shown, g_caret[field]);
    int width = rc.right - rc.left - pf_ui_px(1);
    int max_scroll = field_width(dc, shown, (int)wcslen(shown)) - width;
    if (width < 1) return;
    if (x < g_field_scroll[field]) g_field_scroll[field] = x;
    if (x > g_field_scroll[field] + width) g_field_scroll[field] = x - width;
    if (g_field_scroll[field] > max_scroll) g_field_scroll[field] = max_scroll;
    if (g_field_scroll[field] < 0) g_field_scroll[field] = 0;
}

/* 功能：绘制连接输入框：底色、文本或占位提示、选区高亮和闪烁光标。 */
static void draw_field(HDC dc, RECT input, int field, const wchar_t *placeholder)
{
    wchar_t shown[1024];
    RECT rc = field_text_rect(input, field);
    int saved;
    int x, y;
    TEXTMETRICW metrics;
    g_field_rect[field] = input;
    field_display(field, shown);
    pf_ui_round(dc, input, pf_theme_cur.radius_button, pf_theme_cur.bg_input,
                g_focus == field ? pf_theme_cur.lime_dim : pf_theme_cur.line);
    saved = SaveDC(dc);
    SelectObject(dc, pf_theme_cur.connection_input);
    SetBkMode(dc, TRANSPARENT);
    GetTextMetricsW(dc, &metrics);
    field_keep_visible(dc, field, shown, rc);
    IntersectClipRect(dc, rc.left, rc.top, rc.right, rc.bottom);
    x = rc.left - g_field_scroll[field];
    y = (rc.top + rc.bottom - metrics.tmHeight) / 2;
    SetTextColor(dc, shown[0] ? pf_theme_cur.text : pf_theme_cur.faint);
    TextOutW(dc, shown[0] ? x : rc.left, y,
             shown[0] ? shown : placeholder,
             (int)wcslen(shown[0] ? shown : placeholder));
    if (g_focus == field && g_anchor[field] != g_caret[field]) {
        int start = g_anchor[field] < g_caret[field] ? g_anchor[field] : g_caret[field];
        int end = g_anchor[field] > g_caret[field] ? g_anchor[field] : g_caret[field];
        RECT selection = rc;
        selection.left = x + field_width(dc, shown, start);
        selection.right = x + field_width(dc, shown, end);
        selection.top = y;
        selection.bottom = y + metrics.tmHeight;
        pf_ui_fill(dc, &selection, pf_theme_cur.lime);
        IntersectClipRect(dc, selection.left, selection.top,
                          selection.right, selection.bottom);
        SetTextColor(dc, pf_theme_cur.on_lime);
        TextOutW(dc, x, y, shown, (int)wcslen(shown));
        RestoreDC(dc, saved);
        saved = SaveDC(dc);
        SelectObject(dc, pf_theme_cur.connection_input);
        IntersectClipRect(dc, rc.left, rc.top, rc.right, rc.bottom);
    }
    if (g_focus == field && g_caret_on &&
        (GetFocus() == g_window)) {
        RECT bar;
        int caret_x = x + field_width(dc, shown, g_caret[field]);
        rect_set(&bar, caret_x, input.top + pf_ui_px(7),
                 caret_x + pf_ui_px(1), input.bottom - pf_ui_px(7));
        pf_ui_fill(dc, &bar, pf_theme_cur.lime);
    }
    RestoreDC(dc, saved);
    SecureZeroMemory(shown, sizeof(shown));
}

/* 功能：根据鼠标横坐标计算字段内光标位置；extend 为真时保留选区起点。 */
static void field_click(int field, int mouse_x, int extend)
{
    wchar_t shown[1024];
    const wchar_t *text = field_text(field);
    RECT rc = field_text_rect(g_field_rect[field], field);
    HDC dc = GetDC(g_window);
    HGDIOBJ old = SelectObject(dc, pf_theme_cur.connection_input);
    int target = mouse_x - rc.left + g_field_scroll[field];
    int pos = 0, left = 0;
    field_display(field, shown);
    while (text[pos]) {
        int next = field_next(text, pos);
        int right = field_width(dc, shown, next);
        if (target < left + (right - left) / 2) break;
        pos = next;
        left = right;
    }
    SelectObject(dc, old);
    ReleaseDC(g_window, dc);
    g_caret[field] = pos;
    if (!extend) g_anchor[field] = pos;
    SecureZeroMemory(shown, sizeof(shown));
    field_reset_blink();
}

/* 功能：返回控件当前的交互状态：按下、悬停或普通。 */
static pf_part_state control_part(pf_hit_id id)
{
    if (g_pressed == id)
        return PF_PART_PRESSED;
    if (g_hover == id)
        return PF_PART_HOVER;
    return PF_PART_NORMAL;
}

/* 功能：打开文件对话框选择私钥文件，并把结果填入密钥字段。 */
static void ui_browse_key(void)
{
    OPENFILENAMEW ofn;
    wchar_t file[1024] = L"";
    static const wchar_t filter[] =
        L"私钥文件 (*.pem;*.*)\0*.pem;*.*\0所有文件 (*.*)\0*.*\0";

    memset(&ofn, 0, sizeof(ofn));
    ofn.hwndOwner = g_window;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = file;
    ofn.nMaxFile = sizeof(file) / sizeof(file[0]);
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;

    if (GetOpenFileNameW(&ofn)) {
        wcscpy(g_key, file);
        g_auth = PF_AUTH_KEY;
        g_focus = FIELD_KEY;
        field_caret_to_end(FIELD_KEY);
    }
    InvalidateRect(g_window, &g_layout.rail_card1, FALSE);
}

/* 功能：移动键盘焦点：连接字段 → 会话详情 → 当前可见页面的按钮；dir<0 表示反向。 */
static void ui_focus_move(int dir)
{
    pf_hit_id old_stop = g_kb_focus;
    int old_stop_index = g_kb_focus_index;
    int had_field = g_focus != FIELD_NONE;
    int fields[3];
    int count = 0;
    int pos = -1;

    fields[count++] = FIELD_HOST;
    fields[count++] = FIELD_PORT;
    fields[count++] =
        (g_auth == PF_AUTH_KEY) ? FIELD_KEY : FIELD_PASSWORD;

    for (int i = 0; i < count; i++) {
        if (fields[i] == g_focus)
            pos = i;
    }
    if (g_terminal_focus) {
        g_terminal_focus = 0;
        g_term_cursor_on = 0;
        ui_invalidate(&g_layout.rules_body);
    }
    if (pos >= 0) {
        g_session_focus = 0;
        if (dir > 0 && pos == count - 1 && g_session_scroll_max > 0) {
            g_focus = FIELD_NONE;
            g_session_focus = 1;
            ui_invalidate(&g_layout.rail);
            return;
        }
        if (pos + dir >= 0 && pos + dir < count)
            g_focus = fields[pos + dir];
        else if (kb_focus_enter(dir))
            g_focus = FIELD_NONE;
        else
            g_focus = fields[dir > 0 ? 0 : count - 1];
    } else if (g_kb_focus != HIT_NONE) {
        g_session_focus = 0;
        if (!kb_focus_step(dir))
            g_focus = fields[dir > 0 ? 0 : count - 1];
    } else {
        g_session_focus = 0;
        g_focus = fields[dir > 0 ? 0 : count - 1];
    }
    if (g_focus != FIELD_NONE)
        field_caret_to_end(g_focus);
    /* Repaint only what changed: the old and new ring rects and, when the
       focus enters or leaves a text field, the caret area. */
    kb_invalidate_hit(old_stop, old_stop_index);
    if (old_stop != g_kb_focus || old_stop_index != g_kb_focus_index)
        kb_invalidate_hit(g_kb_focus, g_kb_focus_index);
    if (had_field || g_focus != FIELD_NONE)
        InvalidateRect(g_window, &g_layout.rail_card1, FALSE);
}

/* 功能：处理连接字段的字符输入，并合并 UTF-16 代理对。 */
static void ui_edit_char(wchar_t ch)
{
    wchar_t insert[2];
    WCHAR high = g_field_high_surrogate;
    if (ch >= 0xD800 && ch <= 0xDBFF) {
        g_field_high_surrogate = ch;
        return;
    }
    g_field_high_surrogate = 0;
    if (ch >= 0xDC00 && ch <= 0xDFFF) {
        if (!high) return;
        insert[0] = high;
        insert[1] = ch;
        field_replace(g_focus, insert, 2);
    } else if (ch >= L' ') {
        field_replace(g_focus, &ch, 1);
    }
}

/* 功能：处理编辑键：删除、方向键、Home/End；按 Shift 时保留选区。 */
static void ui_edit_key(int key)
{
    wchar_t *text = field_text(g_focus);
    int caret = g_caret[g_focus];
    int anchor = g_anchor[g_focus];
    int extend = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    if (!text) return;
    switch (key) {
    case VK_BACK:
    case VK_DELETE:
        if (anchor == caret) {
            g_anchor[g_focus] = key == VK_BACK ? field_prev(text, caret)
                                              : field_next(text, caret);
        }
        field_replace(g_focus, L"", 0);
        return;
    case VK_LEFT:
        caret = !extend && anchor != caret ? (anchor < caret ? anchor : caret)
                                           : field_prev(text, caret);
        break;
    case VK_RIGHT:
        caret = !extend && anchor != caret ? (anchor > caret ? anchor : caret)
                                           : field_next(text, caret);
        break;
    case VK_HOME: caret = 0; break;
    case VK_END: caret = (int)wcslen(text); break;
    default: return;
    }
    g_caret[g_focus] = caret;
    if (!extend) g_anchor[g_focus] = caret;
    field_reset_blink();
}

/* 功能：终端键盘输出回调：把输入的字节交给 SSH shell，队列满时记录警告。 */
static void ui_terminal_output(const char *bytes, size_t length, void *opaque)
{
    (void)opaque;
    if (!g_snap.terminal_ready) return;
    if (pf_app_shell_write(bytes, length) != 0)
        pf_log_write(PF_LOG_WARN, "终端输入未能提交（队列已满）");
}

/* 功能：终端对象尚未创建时，按当前行列数（默认 80×24）创建。 */
static void ui_terminal_ensure(void)
{
    if (g_terminal == NULL)
        g_terminal = pf_terminal_create(g_term_rows ? (int)g_term_rows : 24,
                                        g_term_cols ? (int)g_term_cols : 80,
                                        ui_terminal_output, NULL);
}

static void ui_terminal_follow_input(void);

/* 功能：清除终端选区，并在没有其他拖动/按下操作时释放鼠标捕获。 */
static void ui_terminal_clear_selection(void)
{
    g_term_selecting = g_term_selected = 0;
    if (GetCapture() == g_window && !g_field_drag && g_pressed == HIT_NONE)
        ReleaseCapture();
}

/* 功能：计算当前终端视图首行在回滚缓冲区中的绝对行号。 */
static int ui_terminal_view_start(const pf_terminal_info *info)
{
    int history = pf_terminal_scrollback_count(g_terminal);
    int scroll = info->alternate_screen ? 0 : g_term_scroll;
    if (scroll > history) scroll = history;
    int start = history + info->rows - g_term_visible - scroll;
    return start > 0 ? start : 0;
}

/* 功能：把窗口坐标换算为终端绝对行列坐标，并限制在可视区域内。 */
static void ui_terminal_selection_point(int x, int y, int *row, int *col)
{
    pf_terminal_info info;
    if (pf_terminal_get_info(g_terminal, &info) != 0) return;
    int r = (y - g_term_view_rect.top) / g_term_cell_h;
    int c = (x - g_term_view_rect.left) / g_term_cell_w;
    if (r < 0) r = 0;
    if (r >= g_term_visible) r = g_term_visible - 1;
    if (c < 0) c = 0;
    if (c >= info.cols) c = info.cols - 1;
    r += ui_terminal_view_start(&info);
    int last = pf_terminal_scrollback_count(g_terminal) + info.rows - 1;
    *row = r > last ? last : r;
    *col = c;
}

/* 功能：判断给定单元格是否落在终端选区内。 */
static int ui_terminal_cell_selected(int row, int col)
{
    int a = g_term_anchor_row * 300 + g_term_anchor_col;
    int b = g_term_end_row * 300 + g_term_end_col;
    int p = row * 300 + col;
    return g_term_selected && p >= (a < b ? a : b) && p <= (a > b ? a : b);
}

/* 功能：把终端选区内容复制到剪贴板，成功返回 0。 */
static int ui_terminal_copy_selected(void)
{
    if (!g_term_selected) { MessageBeep(MB_ICONINFORMATION); return -1; }
    char *utf8 = pf_terminal_copy_range(g_terminal, g_term_anchor_row,
        g_term_anchor_col, g_term_end_row, g_term_end_col);
    if (!utf8) return -1;
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, NULL, 0);
    HGLOBAL memory = count ? GlobalAlloc(GMEM_MOVEABLE, (size_t)count * sizeof(wchar_t)) : NULL;
    int rc = -1;
    if (memory) {
        wchar_t *wide = GlobalLock(memory);
        if (wide) {
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, wide, count);
            GlobalUnlock(memory);
            if (OpenClipboard(g_window)) {
                if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory)) {
                    memory = NULL;
                    rc = 0;
                }
                CloseClipboard();
            }
        }
        if (memory) GlobalFree(memory);
    }
    SecureZeroMemory(utf8, strlen(utf8));
    free(utf8);
    if (rc != 0) MessageBeep(MB_ICONWARNING);
    return rc;
}

/* 功能：把剪贴板文本规范化为终端输入，并以括号粘贴方式发送；超限时提示。 */
static void ui_terminal_paste_clipboard(void)
{
    HANDLE handle;
    const wchar_t *text;
    size_t length = 0, count = 0, packet_length = 0;
    wchar_t normalized[PF_APP_SHELL_INPUT_MAX + 1];
    char utf8[PF_APP_SHELL_INPUT_MAX], packet[PF_APP_SHELL_INPUT_MAX];
    const wchar_t *error = NULL;
    if (!g_terminal || !g_snap.terminal_ready || !OpenClipboard(g_window)) return;
    handle = GetClipboardData(CF_UNICODETEXT);
    text = handle ? GlobalLock(handle) : NULL;
    if (!text) { CloseClipboard(); return; }
    size_t available = GlobalSize(handle) / sizeof(wchar_t);
    while (length < available && length <= PF_APP_SHELL_INPUT_MAX && text[length]) length++;
    if (length >= available || length > PF_APP_SHELL_INPUT_MAX) {
        error = L"粘贴内容过长或格式无效。单次最多 2048 个 UTF-8 字节（包括括号粘贴标记），请分段粘贴。";
    } else {
        for (size_t i = 0; i < length; i++) {
            wchar_t ch = text[i];
            if (ch == 13) {
                if (i + 1 < length && text[i + 1] == 10) i++;
            } else if (ch == 10) ch = 13;
            if (ch >= 0x20 || ch == 13 || ch == 9) normalized[count++] = ch;
        }
        if (count) {
            int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
                normalized, (int)count, utf8, sizeof(utf8), NULL, NULL);
            if (bytes <= 0 || pf_terminal_build_paste(g_terminal, utf8,
                (size_t)bytes, packet, sizeof(packet), &packet_length) != 0)
                error = L"粘贴内容超出单次 2048 字节限制（包括括号粘贴标记），或包含无效 Unicode。请分段粘贴。";
        }
    }
    GlobalUnlock(handle);
    CloseClipboard();
    if (!error && packet_length) {
        if (pf_app_shell_write(packet, packet_length) != 0)
            error = L"终端输入队列已满或连接已关闭，粘贴未提交，请稍后重试。";
        else {
            ui_terminal_clear_selection();
            ui_terminal_follow_input();
            InvalidateRect(g_window, &g_layout.rules_body, FALSE);
        }
    }
    SecureZeroMemory(normalized, sizeof(normalized));
    SecureZeroMemory(utf8, sizeof(utf8));
    SecureZeroMemory(packet, sizeof(packet));
    if (error) MessageBoxW(g_window, error, L"终端粘贴", MB_OK | MB_ICONWARNING);
}

/* 功能：回到终端底部（跟随新输出）并显示光标。 */
static void ui_terminal_follow_input(void)
{
    if (g_term_scroll != 0) {
        g_term_scroll = 0;
        pf_terminal_set_scrollback_offset(g_terminal, 0);
        InvalidateRect(g_window, &g_layout.rules_body, FALSE);
    }
    g_term_cursor_on = 1;
}

/* 功能：经用户明确确认后，向当前 shell 发送一条仅作用于本次会话的 ls 配色命令。
   不在连接时自动发送，也不写入 shell 启动配置；单行长度须低于 SSH 输入及规范 TTY 行长度限制。
   依靠确认对话框检查用户是否位于 shell 提示符，不能仅凭终端输出判定 shell 已就绪。 */
static void ui_terminal_init_colors(void)
{
    static const char command[] =
        "if [ -n \"${BASH_VERSION-}${ZSH_VERSION-}\" ]; then "
        "if command ls --color=auto -d . >/dev/null 2>&1; then "
        "export LS_COLORS=\"${LS_COLORS:+${LS_COLORS}:}di=01;34:ex=01;32:ln=01;36\"; "
        "if alias ls >/dev/null 2>&1 || typeset -f ls >/dev/null 2>&1; then "
        "printf '%s\\n' '[portfwd] Palette set; existing ls alias/function preserved. Use: command ls --color=auto'; "
        "else alias ls='ls --color=auto'; printf '%s\\n' '[portfwd] Session ls colors enabled.'; fi; "
        "elif command ls -G -d . >/dev/null 2>&1; then "
        "export CLICOLOR=1 LSCOLORS=ExGxFxdxCxegedabagacad; "
        "printf '%s\\n' '[portfwd] BSD session palette set; existing ls alias/function preserved.'; "
        "else printf '%s\\n' '[portfwd] No supported ls color option; unchanged.'; fi; "
        "else printf '%s\\n' '[portfwd] Bash/Zsh required; unchanged.'; fi\r";
    _Static_assert(sizeof(command) - 1 <= PF_APP_SHELL_INPUT_MAX,
                   "Session color command exceeds the app input limit");
    pf_terminal_info info;
    if (!g_snap.terminal_ready ||
        pf_terminal_get_info(g_terminal, &info) != 0 || info.alternate_screen) {
        MessageBoxW(g_window, L"请先连接终端并退出 Vim 等全屏程序，回到 Bash/Zsh 提示符。",
                    L"初始化会话配色", MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (MessageBoxW(g_window,
            L"将向当前终端发送一条配色命令，仅影响本次会话，不修改配置文件。\n\n"
            L"请确认当前是 Bash 或 Zsh 的空白命令提示符，没有待执行文字，"
            L"也不在密码输入、程序或其它 shell 中。程序无法自动判断提示符。\n\n"
            L"目录蓝色、可执行文件绿色、链接青色；保留已有 ls 别名/函数"
            L"（若其禁用了颜色，普通 ls 仍可能无颜色）。\n\n是否发送？",
            L"初始化会话配色", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
        return;
    /* Connection may have closed while the modal dialog was open. */
    if (!g_snap.terminal_ready ||
        pf_terminal_get_info(g_terminal, &info) != 0 || info.alternate_screen)
        return;
    if (pf_app_shell_write(command, sizeof(command) - 1) != 0) {
        MessageBoxW(g_window, L"配色命令未能提交，请稍后重试。",
                    L"初始化会话配色", MB_OK | MB_ICONWARNING);
        return;
    }
    ui_terminal_follow_input();
    g_terminal_focus = 1;
    InvalidateRect(g_window, &g_layout.rules_body, FALSE);
}

/* 功能：把按键和修饰键转换为终端转义序列发送。 */
static void ui_terminal_send_key(WPARAM key)
{
    VTermKey vkey;
    VTermModifier mods = VTERM_MOD_NONE;
    int ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    int shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    int alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
    ui_terminal_ensure();
    if (ctrl) mods |= VTERM_MOD_CTRL;
    if (shift) mods |= VTERM_MOD_SHIFT;
    if (alt) mods |= VTERM_MOD_ALT;
    switch (key) {
    case VK_RETURN: vkey = VTERM_KEY_ENTER; break;
    case VK_TAB: vkey = VTERM_KEY_TAB; break;
    case VK_BACK: vkey = VTERM_KEY_BACKSPACE; break;
    case VK_ESCAPE: vkey = VTERM_KEY_ESCAPE; break;
    case VK_UP: vkey = VTERM_KEY_UP; break;
    case VK_DOWN: vkey = VTERM_KEY_DOWN; break;
    case VK_LEFT: vkey = VTERM_KEY_LEFT; break;
    case VK_RIGHT: vkey = VTERM_KEY_RIGHT; break;
    case VK_INSERT: vkey = VTERM_KEY_INS; break;
    case VK_DELETE: vkey = VTERM_KEY_DEL; break;
    case VK_HOME: vkey = VTERM_KEY_HOME; break;
    case VK_END: vkey = VTERM_KEY_END; break;
    case VK_PRIOR: vkey = VTERM_KEY_PAGEUP; break;
    case VK_NEXT: vkey = VTERM_KEY_PAGEDOWN; break;
    default:
        if (key >= VK_F1 && key <= VK_F12)
            vkey = VTERM_KEY_FUNCTION((int)(key - VK_F1) + 1);
        else
            return;
    }
    if (g_terminal != NULL) {
        ui_terminal_follow_input();
        pf_terminal_key(g_terminal, vkey, mods);
        InvalidateRect(g_window, &g_layout.rules_body, FALSE);
    }
}

/* 功能：切换布尔设置（开机自启/最小化到托盘/自动重连/主题）并保存配置。 */
static void ui_toggle_setting(pf_hit_id id)
{
    switch (id) {
    case HIT_SET_AUTOSTART:
        g_snap.autostart = !g_snap.autostart;
        pf_tray_autostart_apply(g_snap.autostart);
        break;
    case HIT_SET_MINIMIZE:
        g_snap.start_minimized = !g_snap.start_minimized;
        break;
    case HIT_SET_RECONNECT:
        g_snap.auto_reconnect = !g_snap.auto_reconnect;
        break;
    case HIT_SET_THEME0:
    case HIT_SET_THEME1:
    case HIT_SET_THEME2: {
        pf_theme_kind kind = (pf_theme_kind)((int)id - (int)HIT_SET_THEME0);

        g_snap.theme = (int)kind;
        /* Every pane paints its own surface, so a palette swap must invalidate
           them all instead of just the main window. */
        if (pf_theme_apply(kind) != 0)
            ui_invalidate(NULL);
        break;
    }
    default:
        return;
    }
    ui_save_settings();
}

/* ------------------------------------------------------------------ */
/* Settings workspace page                                           */
/* ------------------------------------------------------------------ */

/* 功能：计算设置页第 index 行开关行的矩形。 */
static void settings_row_rect(int index, RECT *rc)
{
    RECT client;
    int x;
    int right;
    int y;

    client = g_layout.rules;
    client.right = min(client.right, client.left + pf_ui_px(660));
    x = client.left + pf_ui_px(12);
    right = client.right - pf_ui_px(12);
    y = client.top + pf_ui_px(64) + pf_ui_px(54) * index;
    rect_set(rc, x, y, right, y + pf_ui_px(54));
}

/* 功能：绘制设置页：标题和三个带开关的行为选项。 */
static void settings_draw(HDC dc)
{
    RECT client;
    RECT rc;
    RECT row;
    RECT sw;
    static const wchar_t *const labels[3] = {
        L"开机自启", L"最小化到托盘", L"断线自动重连"
    };
    static const pf_hit_id ids[3] = {
        HIT_SET_AUTOSTART, HIT_SET_MINIMIZE, HIT_SET_RECONNECT
    };
    int values[3];

    client = g_layout.rules;
    client.right = min(client.right, client.left + pf_ui_px(660));
    pf_ui_card(dc, client, 0);

    rect_set(&rc, client.left + pf_ui_px(12), client.top + pf_ui_px(16),
             client.right - pf_ui_px(12), client.top + pf_ui_px(48));
    pf_ui_text(dc, pf_theme_cur.display, pf_theme_cur.text, L"行为", rc,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    values[0] = g_snap.autostart;
    values[1] = g_snap.start_minimized;
    values[2] = g_snap.auto_reconnect;

    for (unsigned i = 0; i < 3; i++) {
        settings_row_rect((int)i, &row);
        hit_add(ids[i], row);
        rc = row;
        rc.right -= pf_ui_px(44);
        pf_ui_text(dc, pf_theme_cur.body_sm,
                   g_hover == ids[i] ? pf_theme_cur.text
                                              : pf_theme_cur.muted,
                   labels[i], rc,
                   DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        rect_set(&sw, row.right - pf_ui_px(34), row.top + pf_ui_px(18),
                 row.right, row.top + pf_ui_px(36));
        pf_ui_switch(dc, sw, values[i], g_hover == ids[i]);
    }
}

/* 功能：判断应用会话是否在线（含重试中）。 */
static int app_online(void)
{
    return g_snap.state == PF_APP_ONLINE || g_snap.state == PF_APP_RETRYING;
}

/* 功能：统计指定种类（远程转发/本地转发/SOCKS）的规则数量。 */
static int rule_kind_count(pf_rule_kind kind)
{
    int count = 0;

    for (int i = 0; i < g_snap.rule_total && i < PF_CONFIG_MAX_RULES; i++) {
        if (g_snap.rules[i].rule.kind == kind)
            count++;
    }
    return count;
}

/* 功能：判断当前是否处于转发的“本地→远程”子页。 */
static int forward_local_page(void)
{
    return g_rule_tab == 0 && g_forward_dir != 0;
}

/* 功能：返回当前规则页按标签过滤后的规则数量。 */
static int rule_filtered_count(void)
{
    if (g_rule_tab == 2 || g_rule_tab == 4)
        return 0;
    if (g_rule_tab == 1)
        return rule_kind_count(PF_RULE_SOCKS);
    return rule_kind_count(forward_local_page() ? PF_RULE_LOCAL
                                                : PF_RULE_FORWARD);
}

/* 功能：把过滤后（可见）的索引转换为完整规则索引。 */
static int rule_filtered_index(int visible)
{
    pf_rule_kind kind = g_rule_tab == 1
                            ? PF_RULE_SOCKS
                            : (forward_local_page() ? PF_RULE_LOCAL
                                                    : PF_RULE_FORWARD);
    int seen = 0;

    if (g_rule_tab == 2 || g_rule_tab == 4)
        return -1;
    for (int i = 0; i < g_snap.rule_total && i < PF_CONFIG_MAX_RULES; i++) {
        if (g_snap.rules[i].rule.kind != kind)
            continue;
        if (seen == visible)
            return i;
        seen++;
    }
    return -1;
}

/* 功能：把字节数格式化为带单位的可读文本（B / KiB / MiB / GiB）。 */
static void format_bytes(unsigned long long bytes, wchar_t *dst, size_t cch)
{
    if (bytes < 1024)
        _snwprintf(dst, cch, L"%llu B", bytes);
    else if (bytes < 1024ULL * 1024ULL)
        _snwprintf(dst, cch, L"%.1f KiB", (double)bytes / 1024.0);
    else if (bytes < 1024ULL * 1024ULL * 1024ULL)
        _snwprintf(dst, cch, L"%.1f MiB",
                   (double)bytes / (1024.0 * 1024.0));
    else
        _snwprintf(dst, cch, L"%.1f GiB",
                   (double)bytes / (1024.0 * 1024.0 * 1024.0));
    if (cch > 0)
        dst[cch - 1] = L'\0';
}

typedef struct {
    RECT content;
    RECT note;
    RECT head;
    RECT rows;
    int row_h;
    int visible;
} rule_view;

/* 功能：计算规则列表的视图区域、行高和可见行数，并修正滚动偏移。 */
static rule_view rule_view_calc(void)
{
    rule_view view;
    int pad = pf_ui_px(13);
    int count = rule_filtered_count();

    rect_set(&view.content, g_layout.rules_body.left + pad,
             g_layout.rules_body.top + pf_ui_px(6),
             g_layout.rules_body.right - pad,
             g_layout.rules_body.bottom - pf_ui_px(6));
    view.note = view.content;
    view.note.bottom = view.note.top;
    if (g_rule_tab == 1)
        view.note.bottom = view.note.top + pf_ui_px(26);
    view.head = view.content;
    view.head.top = view.note.bottom;
    view.head.bottom = view.head.top + pf_ui_px(26);
    view.rows = view.content;
    view.rows.top = view.head.bottom;
    view.row_h = pf_ui_px(
        g_layout.rules_body.right - g_layout.rules_body.left < pf_ui_px(580)
            ? 60 : 44);
    view.visible = (view.rows.bottom - view.rows.top) / view.row_h;
    if (view.visible < 1)
        view.visible = 1;

    if (g_rule_scroll > count - view.visible)
        g_rule_scroll = count - view.visible;
    if (g_rule_scroll < 0)
        g_rule_scroll = 0;
    g_rule_visible = view.visible;
    return view;
}

/* 功能：返回客户区纵坐标 y 下对应的完整规则索引，没有则返回 -1。 */
static int rule_row_at(int y)
{
    rule_view view = rule_view_calc();
    int slot;
    int count;

    if (y < view.rows.top || y >= view.rows.bottom)
        return -1;
    slot = (y - view.rows.top) / view.row_h;
    if (slot < 0 || slot >= view.visible)
        return -1;
    slot += g_rule_scroll;
    count = rule_filtered_count();
    if (slot >= count)
        return -1;
    return rule_filtered_index(slot);
}

/* 功能：计算规则行各列（状态、模式、类型、活动数、流量、操作）的 x 坐标。 */
static void rule_columns(RECT body, int socks, int *x)
{
    int status = pf_ui_px(90);
    int mode = pf_ui_px(72);
    int active = pf_ui_px(42);
    int traffic = pf_ui_px(76);
    int actions = pf_ui_px(
        body.right - body.left < pf_ui_px(580) ? 56 : 104);
    int available = (body.right - body.left) - status - mode - active -
                    traffic - actions;
    int flex = available / (socks ? 1 : 2);

    if (flex < pf_ui_px(60))
        flex = pf_ui_px(60);
    x[0] = body.left;
    x[1] = x[0] + status;
    x[2] = x[1] + flex;
    if (socks) {
        x[3] = x[2] + mode;
        x[4] = x[3] + active;
        x[5] = x[4] + traffic;
        x[6] = body.right;
    } else {
        x[3] = x[2] + flex;
        x[4] = x[3] + mode;
        x[5] = x[4] + active;
        x[6] = x[5] + traffic;
        x[7] = body.right;
    }
}

/* 功能：根据会话和规则状态生成规则行的状态文本与徽章样式。 */
static void rule_row_state(const pf_app_rule *row, const wchar_t **label,
                           pf_badge_kind *kind)
{
    if (g_snap.state == PF_APP_OFFLINE || g_snap.state == PF_APP_FATAL ||
        g_snap.state == PF_APP_STOPPING) {
        *label = L"离线";
        *kind = PF_BADGE_GHOST;
    } else if (!row->enabled) {
        *label = L"已停止";
        *kind = PF_BADGE_IDLE;
    } else if (row->bound_port != 0) {
        *label = L"运行";
        *kind = PF_BADGE_ON;
    } else {
        *label = L"启动中";
        *kind = PF_BADGE_BUSY;
    }
}

/* 功能：绘制规则类型标签（SOCKS5 / 本地转发 / TCP 转发）。 */
static void draw_mode_chip(HDC dc, RECT cell, int mode, int dim)
{
    RECT chip = cell;
    const wchar_t *label;
    COLORREF color;
    int width;

    if (mode == 1) {
        label = L"SOCKS5";
        color = pf_theme_cur.cyan;
        width = pf_ui_px(58);
    } else if (mode == 2) {
        label = L"本地转发";
        color = pf_theme_cur.cyan;
        width = pf_ui_px(64);
    } else {
        label = L"TCP 转发";
        color = pf_theme_cur.lime;
        width = pf_ui_px(64);
    }
    chip.left += pf_ui_px(4);
    chip.right = chip.left + width;
    chip.top += pf_ui_px(12);
    chip.bottom = chip.top + pf_ui_px(20);
    pf_ui_round(dc, chip, pf_ui_px(5), pf_theme_cur.chip_bg, pf_theme_cur.line);
    pf_ui_text(dc, pf_theme_cur.mono_small, dim ? pf_theme_cur.faint : color,
               label, chip,
               DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

/* 功能：记录规则命令提交结果；成功时进入等待应用状态。 */
static void rule_command_sent(int rc)
{
    if (rc != 0) {
        g_rule_pending = 0;
        pf_log_write(PF_LOG_WARN, "规则请求未能提交（命令队列已满）");
        return;
    }
    g_rule_pending = 1;
    g_rule_seq_seen = g_snap.rules_seq;
    g_rule_pending_ms = GetTickCount64();
}

/* 功能：启停指定规则；未连接或已有待处理命令时拒绝执行。 */
static void ui_rule_toggle(int index, int enabled)
{
    if (g_rule_pending || index < 0 || index >= g_snap.rule_total)
        return;
    if (!app_online()) {
        pf_log_write(PF_LOG_WARN, "请先建立 SSH 会话再启停规则");
        return;
    }
    rule_command_sent(pf_app_set_rule_enabled(index, enabled));
    InvalidateRect(g_window, &g_layout.rules, FALSE);
}

/* 功能：隐藏撤销提示浮窗并停止其计时器。 */
static void toast_hide(void)
{
    if (g_toast_window != NULL) {
        KillTimer(g_toast_window, 1);
        ShowWindow(g_toast_window, SW_HIDE);
    }
}

/* 功能：按需注册浮窗类并创建撤销提示窗口。 */
static void toast_ensure(void)
{
    if (g_toast_window != NULL)
        return;
    if (!ensure_popup_class(PF_UI_TOAST_CLASS, toast_window_proc,
                            &g_toast_class))
        return;
    g_toast_window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                     PF_UI_TOAST_CLASS, L"", WS_POPUP, 0, 0, 0,
                                     0, g_window, NULL, GetModuleHandleW(NULL),
                                     NULL);
}

/* 功能：在窗口右下角显示撤销提示，保存撤销所需的规则快照并启动自动关闭计时。 */
static void toast_show(const wchar_t *text, int has_undo, int index,
                       const pf_rule *rule, int enabled)
{
    RECT client;
    POINT pt;
    HRGN region;
    int width = pf_ui_px(360);
    int height = pf_ui_px(46);

    toast_ensure();
    if (g_toast_window == NULL)
        return;
    wcscpy(g_toast_text, text);
    g_toast_has_undo = has_undo;
    g_toast_index = index;
    if (rule != NULL)
        g_toast_rule = *rule;
    g_toast_enabled = enabled;
    g_toast_hover = 0;
    g_toast_pressed = 0;

    GetClientRect(g_window, &client);
    pt.x = client.right - width - pf_ui_px(16);
    pt.y = client.bottom - pf_ui_px(24) - pf_ui_px(16) - height;
    ClientToScreen(g_window, &pt);
    region = CreateRoundRectRgn(0, 0, width + 1, height + 1, pf_ui_px(12),
                                pf_ui_px(12));
    SetWindowRgn(g_toast_window, region, TRUE);
    SetWindowPos(g_toast_window, HWND_TOPMOST, pt.x, pt.y, width, height,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    SetTimer(g_toast_window, 1, 6000, NULL);
    InvalidateRect(g_toast_window, NULL, FALSE);
}

/* 功能：删除指定规则，并显示带“撤销”的提示浮窗。 */
static void ui_rule_delete(int index)
{
    pf_app_rule row;
    wchar_t text[200];

    if (g_rule_pending || index < 0 || index >= g_snap.rule_total)
        return;
    row = g_snap.rules[index];
    if (row.rule.kind == PF_RULE_SOCKS)
        _snwprintf(text, 200, L"已删除 SOCKS5 规则 · 127.0.0.1:%u",
                   (unsigned)row.rule.local_port);
    else if (row.rule.kind == PF_RULE_LOCAL)
        _snwprintf(text, 200, L"已删除本地转发 · 本机 %u → 目标 %u",
                   (unsigned)row.rule.local_port,
                   (unsigned)row.rule.remote_port);
    else
        _snwprintf(text, 200, L"已删除规则 · %u → %u",
                   (unsigned)row.rule.remote_port,
                   (unsigned)row.rule.local_port);
    text[199] = L'\0';

    if (pf_app_remove_rule(index) != 0) {
        pf_log_write(PF_LOG_WARN, "删除请求未能提交（命令队列已满）");
        return;
    }
    g_rule_pending = 1;
    g_rule_seq_seen = g_snap.rules_seq;
    g_rule_pending_ms = GetTickCount64();
    toast_show(text, 1, index, &row.rule, row.enabled);
    InvalidateRect(g_window, &g_layout.rules, FALSE);
}

/* 功能：批量启动或停止全部规则；未连接或已有待处理命令时拒绝执行。 */
static void ui_rule_set_all(int enabled)
{
    if (g_rule_pending)
        return;
    if (!app_online()) {
        pf_log_write(PF_LOG_WARN, "请先建立 SSH 会话再批量启停规则");
        return;
    }
    rule_command_sent(pf_app_set_all_rules(enabled));
    InvalidateRect(g_window, &g_layout.rules, FALSE);
}

/* ---------------------------------------------------------------- */
/* New rule dialog                                                  */
/* ---------------------------------------------------------------- */

enum {
    DLG_HIT_NONE = 0,
    DLG_HIT_CLOSE,
    DLG_HIT_REMOTE,
    DLG_HIT_LOCAL,
    DLG_HIT_HOST,
    DLG_HIT_PRESET_R,
    DLG_HIT_PRESET_L,
    DLG_HIT_CANCEL,
    DLG_HIT_SUBMIT
};

typedef struct {
    RECT close;
    RECT host_input;
    RECT remote_input;
    RECT local_input;
    RECT preset_r[5];
    RECT preset_l[4];
    RECT info;
    RECT preview;
    RECT error;
    RECT cancel;
    RECT submit;
} rule_dialog_layout;

/* 功能：按需注册弹窗窗口类；已注册过时直接返回成功。 */
static int ensure_popup_class(const wchar_t *name, WNDPROC proc, int *flag)
{
    WNDCLASSEXW wc;

    if (*flag)
        return 1;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_DROPSHADOW;
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = name;
    if (!RegisterClassExW(&wc) &&
        GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return 0;
    *flag = 1;
    return 1;
}

/* 功能：清空规则对话框的命中区域列表。 */
static void dlg_hit_reset(void)
{
    g_rule_dlg_hit_count = 0;
}

/* 功能：向规则对话框命中列表添加一个区域（可带行索引）。 */
static void dlg_hit_add(int id, RECT rc, int index)
{
    if (g_rule_dlg_hit_count >=
        (int)(sizeof(g_rule_dlg_hits) / sizeof(g_rule_dlg_hits[0])))
        return;
    g_rule_dlg_hits[g_rule_dlg_hit_count].id = (pf_hit_id)id;
    g_rule_dlg_hits[g_rule_dlg_hit_count].rc = rc;
    g_rule_dlg_hits[g_rule_dlg_hit_count].index = index;
    g_rule_dlg_hit_count++;
}

/* 功能：在规则对话框中查找坐标命中的控件 id 并输出行索引。 */
static int dlg_hit_find(int x, int y, int *index)
{
    for (int i = g_rule_dlg_hit_count - 1; i >= 0; i--) {
        if (x >= g_rule_dlg_hits[i].rc.left &&
            x < g_rule_dlg_hits[i].rc.right &&
            y >= g_rule_dlg_hits[i].rc.top &&
            y < g_rule_dlg_hits[i].rc.bottom) {
            if (index != NULL)
                *index = g_rule_dlg_hits[i].index;
            return (int)g_rule_dlg_hits[i].id;
        }
    }
    if (index != NULL)
        *index = -1;
    return DLG_HIT_NONE;
}

/* 功能：按对话框客户区尺寸和当前规则类型计算各控件矩形。 */
static rule_dialog_layout dlg_layout(HWND window)
{
    rule_dialog_layout out;
    RECT client;
    int left = pf_ui_px(22);
    int right;
    int y;
    int chip = pf_ui_px(52);
    int gap = pf_ui_px(6);
    int input_h = pf_ui_px(42);
    int label_h = pf_ui_px(20);
    int preset_h = pf_ui_px(30);
    int i;

    memset(&out, 0, sizeof(out));
    GetClientRect(window, &client);
    right = client.right - pf_ui_px(22);
    rect_set(&out.close, right - pf_ui_px(26), pf_ui_px(16),
             right, pf_ui_px(16) + pf_ui_px(26));

    y = pf_ui_px(56);
    if (g_rule_tab == 0 && g_forward_dir) {
        rect_set(&out.host_input, left, y + label_h, right,
                 y + label_h + input_h);
        y = out.host_input.bottom + pf_ui_px(16);

        rect_set(&out.remote_input, left, y + label_h, right,
                 y + label_h + input_h);
        for (i = 0; i < 5; i++) {
            rect_set(&out.preset_r[i], left + i * (chip + gap),
                     out.remote_input.bottom + pf_ui_px(6),
                     left + i * (chip + gap) + chip,
                     out.remote_input.bottom + pf_ui_px(6) + preset_h);
        }
        y = out.remote_input.bottom + pf_ui_px(6) + preset_h + pf_ui_px(16);
    } else if (g_rule_tab == 0) {
        rect_set(&out.remote_input, left, y + label_h, right,
                 y + label_h + input_h);
        for (i = 0; i < 5; i++) {
            rect_set(&out.preset_r[i], left + i * (chip + gap),
                     out.remote_input.bottom + pf_ui_px(6),
                     left + i * (chip + gap) + chip,
                     out.remote_input.bottom + pf_ui_px(6) + preset_h);
        }
        y = out.remote_input.bottom + pf_ui_px(6) + preset_h + pf_ui_px(16);
    } else {
        rect_set(&out.info, left, y, right, y + pf_ui_px(72));
        y = out.info.bottom + pf_ui_px(16);
    }

    rect_set(&out.local_input, left, y + label_h, right,
             y + label_h + input_h);
    for (i = 0; i < 4; i++) {
        rect_set(&out.preset_l[i], left + i * (chip + gap),
                 out.local_input.bottom + pf_ui_px(6),
                 left + i * (chip + gap) + chip,
                 out.local_input.bottom + pf_ui_px(6) + preset_h);
    }
    y = out.local_input.bottom + pf_ui_px(6) + preset_h + pf_ui_px(16);

    rect_set(&out.preview, left, y, right, y + pf_ui_px(42));
    rect_set(&out.error, left, out.preview.bottom + pf_ui_px(6), right,
             out.preview.bottom + pf_ui_px(24));
    rect_set(&out.cancel, right - pf_ui_px(84) - pf_ui_px(8) - pf_ui_px(128),
             client.bottom - pf_ui_px(14) - pf_ui_px(34),
             right - pf_ui_px(8) - pf_ui_px(128),
             client.bottom - pf_ui_px(14));
    rect_set(&out.submit, right - pf_ui_px(128),
             client.bottom - pf_ui_px(14) - pf_ui_px(34), right,
             client.bottom - pf_ui_px(14));
    return out;
}

/* 功能：判断规则对话框当前是否处于“本地→远程”模式。 */
static int dlg_local_page(void)
{
    return g_rule_tab == 0 && g_forward_dir != 0;
}

/* 功能：返回对话框字段编号对应的文本缓冲区。 */
static wchar_t *dlg_field_text(int field)
{
    if (g_rule_tab == 1)
        return g_rule_dlg_local;
    if (dlg_local_page()) {
        if (field == 0)
            return g_rule_dlg_target;
        return field == 1 ? g_rule_dlg_remote : g_rule_dlg_local;
    }
    return field == 0 ? g_rule_dlg_remote : g_rule_dlg_local;
}

/* 功能：返回对话框字段编号对应的光标位置指针。 */
static int *dlg_field_caret(int field)
{
    if (g_rule_tab == 1)
        return &g_rule_dlg_caret[2];
    if (dlg_local_page())
        return &g_rule_dlg_caret[field < 0 ? 0 : (field > 2 ? 2 : field)];
    if (field == 0)
        return &g_rule_dlg_caret[1];
    return &g_rule_dlg_caret[2];
}

/* 功能：返回对话框当前模式的焦点字段编号，并做范围限制。 */
static int dlg_active_field(void)
{
    if (g_rule_tab == 1)
        return 0;
    if (dlg_local_page())
        return g_rule_dialog_focus < 0
                   ? 0
                   : (g_rule_dialog_focus > 2 ? 2 : g_rule_dialog_focus);
    if (g_rule_dialog_focus < 0 || g_rule_dialog_focus > 1)
        return 0;
    return g_rule_dialog_focus;
}

/* 功能：把对话框点击的命中 id 转换为与模式无关的字段编号。 */
static int dlg_click_field(int id)
{
    if (g_rule_tab == 1)
        return 0;
    if (id == DLG_HIT_HOST)
        return 0;
    if (id == DLG_HIT_REMOTE)
        return dlg_local_page() ? 1 : 0;
    if (id == DLG_HIT_LOCAL)
        return dlg_local_page() ? 2 : 1;
    return -1;
}

/* 功能：设置对话框错误提示文本并重绘。 */
static void dlg_set_error(const wchar_t *text)
{
    wcsncpy(g_rule_dlg_error, text, 159);
    g_rule_dlg_error[159] = L'\0';
    InvalidateRect(g_rule_dialog, NULL, FALSE);
}

/* 功能：清除对话框错误提示（有提示时才重绘）。 */
static void dlg_clear_error(void)
{
    if (g_rule_dlg_error[0] != L'\0') {
        g_rule_dlg_error[0] = L'\0';
        InvalidateRect(g_rule_dialog, NULL, FALSE);
    }
}

/* 功能：绘制规则对话框的输入框：底色、文本/占位提示和闪烁光标。 */
static void dlg_draw_field(HDC dc, RECT rc, const wchar_t *text, int focused,
                           const wchar_t *placeholder)
{
    RECT text_rc = rc;
    int caret = wcslen(text);
    int x;

    pf_ui_round(dc, rc, pf_theme_cur.radius_button, pf_theme_cur.bg_input,
                focused ? pf_theme_cur.line_hover : pf_theme_cur.line);
    text_rc.left += pf_ui_px(11);
    text_rc.right -= pf_ui_px(11);
    if (text[0] == L'\0' && !focused) {
        pf_ui_text(dc, pf_theme_cur.mono, pf_theme_cur.faint, placeholder,
                   text_rc,
                   DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        return;
    }
    pf_ui_text(dc, pf_theme_cur.mono, pf_theme_cur.text, text, text_rc,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    if (focused && g_rule_dlg_caret_on) {
        wchar_t prefix[256];
        int limit = caret < 255 ? caret : 255;

        memcpy(prefix, text, (size_t)limit * sizeof(wchar_t));
        prefix[limit] = L'\0';
        x = rc.left + pf_ui_px(11) +
            pf_ui_text_width(dc, pf_theme_cur.mono, prefix);
        if (x > rc.right - pf_ui_px(3))
            x = rc.right - pf_ui_px(3);
        {
            HPEN pen = CreatePen(PS_SOLID, pf_ui_px(1), pf_theme_cur.lime);
            HGDIOBJ old = SelectObject(dc, pen);

            MoveToEx(dc, x, rc.top + pf_ui_px(9), NULL);
            LineTo(dc, x, rc.bottom - pf_ui_px(9));
            SelectObject(dc, old);
            DeleteObject(pen);
        }
    }
}

/* 功能：绘制常用端口预设按钮。 */
static void dlg_draw_preset(HDC dc, RECT rc, const wchar_t *text,
                            int hovered)
{
    pf_ui_round(dc, rc, pf_ui_px(5),
                hovered ? pf_theme_cur.panel_hover : pf_theme_cur.chip_bg,
                pf_theme_cur.line);
    pf_ui_text(dc, pf_theme_cur.mono_small, pf_theme_cur.muted, text, rc,
               DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

/* 功能：绘制整个规则对话框（标题、字段、预设、预览、错误提示和按钮）并重建命中表。 */
static void rule_dialog_paint(HWND window, HDC hdc, RECT client)
{
    static const wchar_t *preset_r[5] = {L"443", L"8080", L"53", L"80",
                                         L"8000"};
    static const wchar_t *preset_l[4] = {L"443", L"8080", L"1080",
                                         L"8090"};
    rule_dialog_layout layout;
    pf_ui_buffer buffer;
    RECT rc;
    RECT title;
    RECT label;
    RECT footer_note;
    int field = dlg_active_field();

    layout = dlg_layout(window);
    dlg_hit_reset();
    dlg_hit_add(DLG_HIT_CLOSE, layout.close, -1);

    if (!pf_ui_buffer_begin(hdc, &client, pf_theme_cur.bg_soft, &buffer))
        return;
    rc = client;
    InflateRect(&rc, -1, -1);
    pf_ui_round(buffer.dc, rc, pf_theme_cur.radius_card,
                pf_theme_cur.panel_raised, pf_theme_cur.line_2);

    rect_set(&title, pf_ui_px(22), pf_ui_px(16), pf_ui_px(300),
             pf_ui_px(44));
    pf_ui_text(buffer.dc, pf_theme_cur.body_semi, pf_theme_cur.text,
               g_rule_edit_index >= 0 ? L"编辑规则" : dlg_local_page()
                   ? L"新建本地转发规则"
                   : (g_rule_tab == 0 ? L"新建端口转发规则"
                                      : L"新建 SOCKS5 代理"),
               title, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    rc = layout.close;
    pf_ui_round(buffer.dc, rc, pf_ui_px(5),
                g_rule_dialog_hover == DLG_HIT_CLOSE
                    ? pf_theme_cur.panel_hover
                    : PF_COLOR_NONE,
                PF_COLOR_NONE);
    pf_ui_text(buffer.dc, pf_theme_cur.body, pf_theme_cur.muted, L"×", rc,
               DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    if (dlg_local_page()) {
        rect_set(&label, pf_ui_px(22), layout.host_input.top - pf_ui_px(16),
                 pf_ui_px(420), layout.host_input.top);
        pf_ui_text(buffer.dc, pf_theme_cur.mono_small, pf_theme_cur.faint,
                   L"目标主机 · 由服务器侧解析连接", label,
                   DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        dlg_draw_field(buffer.dc, layout.host_input, g_rule_dlg_target,
                       field == 0, L"例如 10.0.0.8");
        dlg_hit_add(DLG_HIT_HOST, layout.host_input, -1);

        rect_set(&label, pf_ui_px(22), layout.remote_input.top - pf_ui_px(16),
                 pf_ui_px(420), layout.remote_input.top);
        pf_ui_text(buffer.dc, pf_theme_cur.mono_small, pf_theme_cur.faint,
                   L"目标端口 · 远程服务", label,
                   DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        dlg_draw_field(buffer.dc, layout.remote_input, g_rule_dlg_remote,
                       field == 1, L"例如 80");
        dlg_hit_add(DLG_HIT_REMOTE, layout.remote_input, -1);
        for (int i = 0; i < 5; i++) {
            dlg_draw_preset(buffer.dc, layout.preset_r[i], preset_r[i],
                            g_rule_dialog_hover == DLG_HIT_PRESET_R &&
                                g_rule_dialog_hover_index == i);
            dlg_hit_add(DLG_HIT_PRESET_R, layout.preset_r[i], i);
        }
    } else if (g_rule_tab == 0) {
        rect_set(&label, pf_ui_px(22), layout.remote_input.top - pf_ui_px(16),
                 pf_ui_px(420), layout.remote_input.top);
        pf_ui_text(buffer.dc, pf_theme_cur.mono_small, pf_theme_cur.faint,
                   L"远程端口 · 服务器监听 0.0.0.0", label,
                   DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        dlg_draw_field(buffer.dc, layout.remote_input, g_rule_dlg_remote,
                       field == 0, L"例如 443");
        dlg_hit_add(DLG_HIT_REMOTE, layout.remote_input, -1);
        for (int i = 0; i < 5; i++) {
            dlg_draw_preset(buffer.dc, layout.preset_r[i], preset_r[i],
                            g_rule_dialog_hover == DLG_HIT_PRESET_R &&
                                g_rule_dialog_hover_index == i);
            dlg_hit_add(DLG_HIT_PRESET_R, layout.preset_r[i], i);
        }
    } else {
        RECT info_title;
        RECT info_sub;

        pf_ui_round(buffer.dc, layout.info, pf_theme_cur.radius_button,
                    pf_theme_cur.bg_input, pf_theme_cur.line);
        info_title = layout.info;
        info_title.left += pf_ui_px(12);
        info_title.top += pf_ui_px(10);
        info_sub = info_title;
        info_sub.top += pf_ui_px(22);
        info_sub.bottom = layout.info.bottom - pf_ui_px(6);
        pf_ui_text(buffer.dc, pf_theme_cur.body_sm, pf_theme_cur.cyan,
                   L"SOCKS5 · 仅支持 CONNECT", info_title,
                   DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
        pf_ui_text(buffer.dc, pf_theme_cur.body_sm, pf_theme_cur.muted,
                   L"浏览器或客户端经本机代理直连目标，不做远程转发。",
                   info_sub,
                   DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS |
                       DT_NOPREFIX);
    }

    rect_set(&label, pf_ui_px(22), layout.local_input.top - pf_ui_px(16),
             pf_ui_px(420), layout.local_input.top);
    pf_ui_text(buffer.dc, pf_theme_cur.mono_small, pf_theme_cur.faint,
               dlg_local_page() ? L"本机监听端口 · 仅绑定 127.0.0.1"
                                : L"本地端口 · 目标 127.0.0.1",
               label, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    dlg_draw_field(buffer.dc, layout.local_input, g_rule_dlg_local,
                   field == (g_rule_tab == 1
                                 ? 0
                                 : (dlg_local_page() ? 2 : 1)),
                   L"例如 8080");
    dlg_hit_add(DLG_HIT_LOCAL, layout.local_input, -1);
    for (int i = 0; i < 4; i++) {
        dlg_draw_preset(buffer.dc, layout.preset_l[i], preset_l[i],
                        g_rule_dialog_hover == DLG_HIT_PRESET_L &&
                            g_rule_dialog_hover_index == i);
        dlg_hit_add(DLG_HIT_PRESET_L, layout.preset_l[i], i);
    }

    {
        wchar_t preview[160];
        RECT pv_title;
        RECT pv_value;

        pf_ui_round(buffer.dc, layout.preview, pf_theme_cur.radius_button,
                    pf_theme_cur.panel, pf_theme_cur.line);
        pv_title = layout.preview;
        pv_title.left += pf_ui_px(11);
        pv_title.top += pf_ui_px(4);
        pv_title.bottom = pv_title.top + pf_ui_px(12);
        pv_value = layout.preview;
        pv_value.left += pf_ui_px(11);
        pv_value.top += pf_ui_px(16);
        pv_value.bottom -= pf_ui_px(4);
        pf_ui_text(buffer.dc, pf_theme_cur.mono_small, pf_theme_cur.faint,
                   L"规则预览", pv_title,
                   DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
        if (dlg_local_page())
            _snwprintf(preview, 160, L"127.0.0.1:%ls  →  %ls:%ls",
                       g_rule_dlg_local[0] ? g_rule_dlg_local : L"?",
                       g_rule_dlg_target[0] ? g_rule_dlg_target : L"?",
                       g_rule_dlg_remote[0] ? g_rule_dlg_remote : L"?");
        else if (g_rule_tab == 0)
            _snwprintf(preview, 160, L"0.0.0.0:%ls  →  127.0.0.1:%ls",
                       g_rule_dlg_remote[0] ? g_rule_dlg_remote : L"?",
                       g_rule_dlg_local[0] ? g_rule_dlg_local : L"?");
        else
            _snwprintf(preview, 160, L"127.0.0.1:%ls  →  SOCKS5 (CONNECT)",
                       g_rule_dlg_local[0] ? g_rule_dlg_local : L"?");
        preview[159] = L'\0';
        pf_ui_text(buffer.dc, pf_theme_cur.mono_small, pf_theme_cur.text,
                   preview, pv_value,
                   DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS |
                       DT_NOPREFIX);
    }

    if (g_rule_dlg_error[0] != L'\0')
        pf_ui_text(buffer.dc, pf_theme_cur.body_sm, pf_theme_cur.red,
                   g_rule_dlg_error, layout.error,
                   DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                       DT_NOPREFIX);
    footer_note = layout.cancel;
    footer_note.left = pf_ui_px(22);
    footer_note.right = layout.cancel.left - pf_ui_px(12);
    pf_ui_text(buffer.dc, pf_theme_cur.body_sm, pf_theme_cur.faint,
               g_rule_edit_index >= 0 ? L"保存后应用修改，保留规则启停状态。" :
               (app_online() ? L"创建后立即在当前会话中启动。"
                            : L"规则先保存，建立会话后自动启动。"),
               footer_note,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                   DT_NOPREFIX);

    pf_ui_button(buffer.dc, layout.cancel, L"取消", PF_BUTTON_GHOST,
                 g_rule_dialog_pressed == DLG_HIT_CANCEL
                     ? PF_PART_PRESSED
                     : (g_rule_dialog_hover == DLG_HIT_CANCEL ? PF_PART_HOVER
                                                             : PF_PART_NORMAL));
    pf_ui_button(buffer.dc, layout.submit,
                 g_rule_edit_index >= 0 ? L"保存修改" :
                 (app_online() ? L"创建并启动" : L"创建规则"), PF_BUTTON_PRIMARY,
                 g_rule_dialog_pressed == DLG_HIT_SUBMIT
                     ? PF_PART_PRESSED
                     : (g_rule_dialog_hover == DLG_HIT_SUBMIT ? PF_PART_HOVER
                                                             : PF_PART_NORMAL));
    dlg_hit_add(DLG_HIT_CANCEL, layout.cancel, -1);
    dlg_hit_add(DLG_HIT_SUBMIT, layout.submit, -1);

    pf_ui_buffer_end(&buffer, &client);
}

/* 功能：把对话框中的端口文本解析为 1–65535，失败返回 -1。 */
static int dlg_parse_port(const wchar_t *text, unsigned short *out)
{
    wchar_t *end = NULL;
    unsigned long value;

    if (text == NULL || text[0] == L'\0')
        return -1;
    value = wcstoul(text, &end, 10);
    if (end == NULL || *end != L'\0')
        return -1;
    if (value < 1 || value > 65535)
        return -1;
    *out = (unsigned short)value;
    return 0;
}

/* 功能：校验并提交新建/编辑规则请求（端口范围、重复端口、目标主机等）。 */
static void rule_dialog_submit(void)
{
    unsigned short remote = 0;
    unsigned short local = 0;
    pf_rule_kind kind = g_rule_tab == 1
                            ? PF_RULE_SOCKS
                            : (dlg_local_page() ? PF_RULE_LOCAL
                                                : PF_RULE_FORWARD);
    char target[sizeof(((pf_rule *)0)->target_host)] = "";

    if (g_rule_pending)
        return;
    if (g_rule_edit_index < 0 && g_snap.rule_total >= PF_CONFIG_MAX_RULES) {
        dlg_set_error(L"最多支持 64 条规则");
        return;
    }
    if (kind == PF_RULE_FORWARD) {
        if (dlg_parse_port(g_rule_dlg_remote, &remote) != 0) {
            dlg_set_error(L"远程端口需为 1–65535 的整数");
            return;
        }
        for (int i = 0; i < g_snap.rule_total && i < PF_CONFIG_MAX_RULES; i++) {
            if (i != g_rule_edit_index &&
                g_snap.rules[i].rule.kind == PF_RULE_FORWARD &&
                g_snap.rules[i].rule.remote_port == remote) {
                dlg_set_error(L"该远程端口已有转发规则");
                return;
            }
        }
    } else if (kind == PF_RULE_LOCAL) {
        int n;

        if (g_rule_dlg_target[0] == L'\0') {
            dlg_set_error(L"请填写目标主机");
            return;
        }
        n = WideCharToMultiByte(CP_UTF8, 0, g_rule_dlg_target, -1, target,
                                (int)sizeof(target), NULL, NULL);
        if (n <= 0) {
            dlg_set_error(L"目标主机无法转换为 UTF-8");
            return;
        }
        if (dlg_parse_port(g_rule_dlg_remote, &remote) != 0) {
            dlg_set_error(L"目标端口需为 1–65535 的整数");
            return;
        }
    } else if (g_rule_edit_index < 0 && rule_kind_count(PF_RULE_SOCKS) >= 1) {
        dlg_set_error(L"只能创建一条 SOCKS5 规则");
        return;
    }
    if (dlg_parse_port(g_rule_dlg_local, &local) != 0) {
        dlg_set_error(kind == PF_RULE_LOCAL
                          ? L"本机监听端口需为 1–65535 的整数"
                          : L"本地端口需为 1–65535 的整数");
        return;
    }
    if (kind == PF_RULE_LOCAL || kind == PF_RULE_SOCKS) {
        for (int i = 0; i < g_snap.rule_total && i < PF_CONFIG_MAX_RULES; i++) {
            if (i != g_rule_edit_index &&
                (g_snap.rules[i].rule.kind == PF_RULE_LOCAL ||
                 g_snap.rules[i].rule.kind == PF_RULE_SOCKS) &&
                g_snap.rules[i].rule.local_port == local) {
                dlg_set_error(L"该本机端口已有监听规则");
                return;
            }
        }
    }

    pf_rule updated = {0};
    updated.kind = kind;
    updated.remote_port = remote;
    updated.local_port = local;
    memcpy(updated.target_host, target, sizeof(target));
    int rc = g_rule_edit_index >= 0
        ? pf_app_update_rule(g_rule_edit_index, &updated)
        : pf_app_add_rule_ex(kind, remote, local,
                            kind == PF_RULE_LOCAL ? target : NULL);
    if (rc != 0) {
        dlg_set_error(L"请求未能提交，请稍后重试");
        return;
    }
    g_rule_pending = 1;
    g_rule_seq_seen = g_snap.rules_seq;
    g_rule_pending_ms = GetTickCount64();
    DestroyWindow(g_rule_dialog);
    toast_show(g_rule_edit_index >= 0 ? L"修改请求已提交" :
               (app_online() ? L"规则已创建并开始应用"
                            : L"规则已创建，建立会话后自动启动"),
               0, 0, NULL, 0);
}

/* 功能：向对话框当前字段插入一个字符（按字段类型过滤并更新光标）。 */
static void rule_dialog_accept_char(wchar_t ch)
{
    int field = dlg_active_field();
    wchar_t *text = dlg_field_text(field);
    int *caret = dlg_field_caret(field);
    int length = (int)wcslen(text);

    if (dlg_local_page() && field == 0) {
        /* Target host: printable ASCII, no spaces or control characters. */
        if (ch <= L' ' || ch >= 0x7F || length >= 255)
            return;
    } else if (ch < L'0' || ch > L'9' || length >= 5) {
        return;
    }
    if (*caret > length)
        *caret = length;
    memmove(&text[*caret + 1], &text[*caret],
            (size_t)(length - *caret + 1) * sizeof(wchar_t));
    text[*caret] = ch;
    (*caret)++;
    dlg_clear_error();
    InvalidateRect(g_rule_dialog, NULL, FALSE);
}

/* 功能：处理对话框按键：Esc 关闭、Enter 提交、Tab 切字段以及编辑键。 */
static void rule_dialog_key(int vk)
{
    int field = dlg_active_field();
    wchar_t *text = dlg_field_text(field);
    int *caret = dlg_field_caret(field);
    int length = (int)wcslen(text);

    if (vk == VK_ESCAPE) {
        DestroyWindow(g_rule_dialog);
        return;
    }
    if (vk == VK_RETURN) {
        rule_dialog_submit();
        return;
    }
    if (vk == VK_TAB) {
        int max = dlg_local_page() ? 2 : (g_rule_tab == 1 ? 0 : 1);

        if (max > 0) {
            g_rule_dialog_focus = field >= max ? 0 : field + 1;
            *dlg_field_caret(g_rule_dialog_focus) =
                (int)wcslen(dlg_field_text(g_rule_dialog_focus));
            InvalidateRect(g_rule_dialog, NULL, FALSE);
        }
        return;
    }
    if (*caret > length)
        *caret = length;
    if (vk == VK_LEFT) {
        if (*caret > 0)
            (*caret)--;
    } else if (vk == VK_RIGHT) {
        if (*caret < length)
            (*caret)++;
    } else if (vk == VK_HOME) {
        *caret = 0;
    } else if (vk == VK_END) {
        *caret = length;
    } else if (vk == VK_BACK) {
        if (*caret > 0) {
            memmove(&text[*caret - 1], &text[*caret],
                    (size_t)(length - *caret + 1) * sizeof(wchar_t));
            (*caret)--;
            dlg_clear_error();
        }
    } else if (vk == VK_DELETE) {
        if (*caret < length) {
            memmove(&text[*caret], &text[*caret + 1],
                    (size_t)(length - *caret) * sizeof(wchar_t));
            dlg_clear_error();
        }
    }
    InvalidateRect(g_rule_dialog, NULL, FALSE);
}

/* 功能：处理对话框点击：关闭/取消、聚焦字段、填入端口预设或提交。 */
static void rule_dialog_click(int id, int index)
{
    switch (id) {
    case DLG_HIT_CLOSE:
    case DLG_HIT_CANCEL:
        DestroyWindow(g_rule_dialog);
        break;
    case DLG_HIT_HOST:
    case DLG_HIT_REMOTE:
    case DLG_HIT_LOCAL:
        g_rule_dialog_focus = dlg_click_field(id);
        g_rule_dialog_focus = dlg_active_field();
        *dlg_field_caret(g_rule_dialog_focus) =
            (int)wcslen(dlg_field_text(g_rule_dialog_focus));
        InvalidateRect(g_rule_dialog, NULL, FALSE);
        break;
    case DLG_HIT_PRESET_R:
        if (index >= 0 && index < 5) {
            static const wchar_t *presets[5] = {L"443", L"8080", L"53", L"80",
                                               L"8000"};
            g_rule_dialog_focus = dlg_local_page() ? 1 : 0;
            wcscpy(g_rule_dlg_remote, presets[index]);
            g_rule_dlg_caret[1] = (int)wcslen(g_rule_dlg_remote);
            dlg_clear_error();
            InvalidateRect(g_rule_dialog, NULL, FALSE);
        }
        break;
    case DLG_HIT_PRESET_L:
        if (index >= 0 && index < 4) {
            static const wchar_t *presets[4] = {L"443", L"8080", L"1080",
                                               L"8090"};
            g_rule_dialog_focus = dlg_local_page() ? 2 : 1;
            wcscpy(g_rule_dlg_local, presets[index]);
            g_rule_dlg_caret[2] = (int)wcslen(g_rule_dlg_local);
            dlg_clear_error();
            InvalidateRect(g_rule_dialog, NULL, FALSE);
        }
        break;
    case DLG_HIT_SUBMIT:
        rule_dialog_submit();
        break;
    }
}

/* 功能：规则对话框窗口过程：绘制、鼠标/键盘输入、光标闪烁计时和销毁清理。 */
static LRESULT CALLBACK rule_dialog_proc(HWND window, UINT message,
                                         WPARAM wparam, LPARAM lparam)
{
    switch (message) {
    case WM_CREATE:
        SetTimer(window, 1, 530, NULL);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        RECT client;

        BeginPaint(window, &ps);
        GetClientRect(window, &client);
        rule_dialog_paint(window, ps.hdc, client);
        EndPaint(window, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        POINT pt;
        int id;
        int index = -1;

        pt.x = GET_X_LPARAM(lparam);
        pt.y = GET_Y_LPARAM(lparam);
        id = dlg_hit_find(pt.x, pt.y, &index);
        if (id != g_rule_dialog_hover || index != g_rule_dialog_hover_index) {
            g_rule_dialog_hover = id;
            g_rule_dialog_hover_index = index;
            InvalidateRect(window, NULL, FALSE);
        }
        {
            TRACKMOUSEEVENT track;

            track.cbSize = sizeof(track);
            track.dwFlags = TME_LEAVE;
            track.hwndTrack = window;
            track.dwHoverTime = 0;
            TrackMouseEvent(&track);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g_rule_dialog_hover = DLG_HIT_NONE;
        g_rule_dialog_hover_index = -1;
        g_rule_dialog_pressed = DLG_HIT_NONE;
        InvalidateRect(window, NULL, FALSE);
        return 0;
    case WM_LBUTTONDOWN: {
        POINT pt;
        int id;
        int index = -1;

        pt.x = GET_X_LPARAM(lparam);
        pt.y = GET_Y_LPARAM(lparam);
        id = dlg_hit_find(pt.x, pt.y, &index);
        g_rule_dialog_pressed = id;
        if (id == DLG_HIT_HOST || id == DLG_HIT_REMOTE || id == DLG_HIT_LOCAL) {
            g_rule_dialog_focus = dlg_click_field(id);
            g_rule_dialog_focus = dlg_active_field();
            *dlg_field_caret(g_rule_dialog_focus) =
                (int)wcslen(dlg_field_text(g_rule_dialog_focus));
        }
        InvalidateRect(window, NULL, FALSE);
        return 0;
    }
    case WM_LBUTTONUP: {
        POINT pt;
        int id;
        int index = -1;
        int pressed = g_rule_dialog_pressed;

        pt.x = GET_X_LPARAM(lparam);
        pt.y = GET_Y_LPARAM(lparam);
        id = dlg_hit_find(pt.x, pt.y, &index);
        g_rule_dialog_pressed = DLG_HIT_NONE;
        if (id == pressed && id != DLG_HIT_NONE)
            rule_dialog_click(id, index);
        else
            InvalidateRect(window, NULL, FALSE);
        return 0;
    }
    case WM_CHAR:
        if ((wparam >= L'0' && wparam <= L'9') ||
            (dlg_local_page() && dlg_active_field() == 0 && wparam > L' ' &&
             wparam < 0x7F))
            rule_dialog_accept_char((wchar_t)wparam);
        return 0;
    case WM_KEYDOWN:
        rule_dialog_key((int)wparam);
        return 0;
    case WM_TIMER:
        if (wparam == 1) {
            g_rule_dlg_caret_on = !g_rule_dlg_caret_on;
            InvalidateRect(window, NULL, FALSE);
        }
        return 0;
    case WM_CLOSE:
        DestroyWindow(window);
        return 0;
    case WM_DESTROY:
        KillTimer(window, 1);
        g_rule_dialog = NULL;
        return 0;
    default:
        return DefWindowProcW(window, message, wparam, lparam);
    }
}

/* 功能：打开规则对话框（新建或编辑）并运行模态消息循环，关闭后恢复主窗口。 */
static void ui_rule_dialog_open(int edit_index)
{
    RECT main_rc;
    MSG msg;
    int width = pf_ui_px(460);
    int height =
        pf_ui_px(g_rule_tab == 0 && g_forward_dir ? 500 : 380);
    int x;
    int y;

    if (g_rule_dialog != NULL || g_rule_pending)
        return;
    if (edit_index >= g_snap.rule_total)
        return;
    g_rule_edit_index = edit_index;
    if (edit_index < 0 && g_snap.rule_total >= PF_CONFIG_MAX_RULES) {
        pf_log_write(PF_LOG_WARN, "规则数量已达上限（64 条）");
        return;
    }
    if (!ensure_popup_class(PF_UI_RULE_CLASS, rule_dialog_proc,
                            &g_rule_dialog_class))
        return;

    g_rule_dlg_remote[0] = L'\0';
    g_rule_dlg_local[0] = L'\0';
    g_rule_dlg_target[0] = L'\0';
    g_rule_dlg_caret[0] = 0;
    g_rule_dlg_caret[1] = 0;
    g_rule_dlg_caret[2] = 0;
    if (edit_index >= 0) {
        const pf_rule *rule = &g_snap.rules[edit_index].rule;
        _snwprintf(g_rule_dlg_remote, 6, L"%u", (unsigned)rule->remote_port);
        _snwprintf(g_rule_dlg_local, 6, L"%u", (unsigned)rule->local_port);
        pf_utf8_to_wide(rule->target_host, g_rule_dlg_target, 256);
        g_rule_dlg_caret[0] = (int)wcslen(g_rule_dlg_target);
        g_rule_dlg_caret[1] = (int)wcslen(g_rule_dlg_remote);
        g_rule_dlg_caret[2] = (int)wcslen(g_rule_dlg_local);
    }
    g_rule_dlg_error[0] = L'\0';
    g_rule_dialog_focus = 0;
    g_rule_dialog_hover = DLG_HIT_NONE;
    g_rule_dialog_pressed = DLG_HIT_NONE;
    g_rule_dlg_caret_on = 1;
    g_rule_dialog_hover_index = -1;

    GetWindowRect(g_window, &main_rc);
    x = main_rc.left + ((main_rc.right - main_rc.left) - width) / 2;
    y = main_rc.top + ((main_rc.bottom - main_rc.top) - height) / 2;
    g_rule_dialog = CreateWindowExW(WS_EX_TOOLWINDOW, PF_UI_RULE_CLASS,
                                    L"新建规则", WS_POPUP, x, y, width, height,
                                    g_window, NULL, GetModuleHandleW(NULL),
                                    NULL);
    if (g_rule_dialog == NULL)
        return;

    {
        HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1,
                                         pf_ui_px(12), pf_ui_px(12));

        SetWindowRgn(g_rule_dialog, region, TRUE);
    }

    ShowWindow(g_rule_dialog, SW_SHOWNORMAL);
    UpdateWindow(g_rule_dialog);
    SetForegroundWindow(g_rule_dialog);
    SetFocus(g_rule_dialog);
    EnableWindow(g_window, FALSE);

    while (g_rule_dialog != NULL) {
        BOOL got = GetMessageW(&msg, NULL, 0, 0);

        if (got <= 0) {
            if (got == 0)
                PostQuitMessage((int)msg.wParam);
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_rule_dialog != NULL)
        DestroyWindow(g_rule_dialog);
    EnableWindow(g_window, TRUE);
    SetForegroundWindow(g_window);
    InvalidateRect(g_window, NULL, FALSE);
}

/* 功能：计算撤销提示浮窗中“撤销”按钮的矩形。 */
static RECT toast_undo_rect(void)
{
    RECT client;
    RECT rc;

    GetClientRect(g_toast_window, &client);
    rect_set(&rc, client.right - pf_ui_px(16) - pf_ui_px(64),
             client.top + pf_ui_px(11), client.right - pf_ui_px(16),
             client.bottom - pf_ui_px(11));
    return rc;
}

/* 功能：撤销提示浮窗的窗口过程：绘制提示和“撤销”按钮，处理悬停、点击与自动隐藏定时器。 */
static LRESULT CALLBACK toast_window_proc(HWND window, UINT message,
                                          WPARAM wparam, LPARAM lparam)
{
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        RECT client;
        RECT rc;
        RECT undo;
        pf_ui_buffer buffer;

        BeginPaint(window, &ps);
        GetClientRect(window, &client);
        if (pf_ui_buffer_begin(ps.hdc, &client, pf_theme_cur.bg_soft, &buffer)) {
            rc = client;
            InflateRect(&rc, -1, -1);
            pf_ui_round(buffer.dc, rc, pf_theme_cur.radius_card,
                        pf_theme_cur.panel_2, pf_theme_cur.line_hover);
            undo = toast_undo_rect();
            if (g_toast_has_undo) {
                pf_ui_button(buffer.dc, undo, L"撤销", PF_BUTTON_GHOST,
                             g_toast_pressed == 1
                                 ? PF_PART_PRESSED
                                 : (g_toast_hover == 1 ? PF_PART_HOVER
                                                       : PF_PART_NORMAL));
            }
            rc = client;
            rc.left += pf_ui_px(16);
            rc.right = undo.left - pf_ui_px(8);
            pf_ui_text(buffer.dc, pf_theme_cur.body_sm, pf_theme_cur.text,
                       g_toast_text, rc,
                       DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                       DT_NOPREFIX);
            pf_ui_buffer_end(&buffer, &client);
        }
        EndPaint(window, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        POINT pt;
        RECT undo = toast_undo_rect();
        int hover = 0;

        pt.x = GET_X_LPARAM(lparam);
        pt.y = GET_Y_LPARAM(lparam);
        if (g_toast_has_undo && PtInRect(&undo, pt))
            hover = 1;
        if (hover != g_toast_hover) {
            g_toast_hover = hover;
            InvalidateRect(window, NULL, FALSE);
        }
        {
            TRACKMOUSEEVENT track;

            track.cbSize = sizeof(track);
            track.dwFlags = TME_LEAVE;
            track.hwndTrack = window;
            track.dwHoverTime = 0;
            TrackMouseEvent(&track);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g_toast_hover = 0;
        g_toast_pressed = 0;
        InvalidateRect(window, NULL, FALSE);
        return 0;
    case WM_LBUTTONDOWN: {
        POINT pt;
        RECT undo = toast_undo_rect();

        pt.x = GET_X_LPARAM(lparam);
        pt.y = GET_Y_LPARAM(lparam);
        g_toast_pressed = (g_toast_has_undo && PtInRect(&undo, pt)) ? 1 : 0;
        if (g_toast_pressed)
            SetCapture(window);
        InvalidateRect(window, NULL, FALSE);
        return 0;
    }
    case WM_LBUTTONUP: {
        POINT pt;
        RECT undo = toast_undo_rect();
        int pressed = g_toast_pressed;

        pt.x = GET_X_LPARAM(lparam);
        pt.y = GET_Y_LPARAM(lparam);
        if (GetCapture() == window)
            ReleaseCapture();
        g_toast_pressed = 0;
        if (pressed && PtInRect(&undo, pt) && g_toast_has_undo) {
            toast_hide();
            rule_command_sent(pf_app_restore_rule(g_toast_index, &g_toast_rule,
                                                  g_toast_enabled));
            InvalidateRect(g_window, &g_layout.rules, FALSE);
        }
        InvalidateRect(window, NULL, FALSE);
        return 0;
    }
    case WM_TIMER:
        if (wparam == 1) {
            KillTimer(window, 1);
            ShowWindow(window, SW_HIDE);
        }
        return 0;
    case WM_DESTROY:
        KillTimer(window, 1);
        g_toast_window = NULL;
        return 0;
    default:
        return DefWindowProcW(window, message, wparam, lparam);
    }
}

/* ---------------------------------------------------------------- */
/* Rule context menu                                                */
/* ---------------------------------------------------------------- */

/* 功能：返回上下文菜单每一项的高度（物理像素）。 */
static int menu_item_height(void)
{
    return pf_ui_px(34);
}

/* 功能：计算上下文菜单第 item 项的客户区矩形。 */
static RECT menu_item_rect(int item)
{
    RECT client;
    RECT rc;

    GetClientRect(g_menu_window, &client);
    rc.top = pf_ui_px(6) + item * menu_item_height();
    rc.bottom = rc.top + menu_item_height();
    rc.left = pf_ui_px(6);
    rc.right = client.right - pf_ui_px(6);
    return rc;
}

/* 功能：返回客户区坐标下的菜单项索引（未命中返回 -1）；直接使用按键消息携带的坐标，
   使激活不依赖悬停跟踪。 */
static int menu_item_at(int x, int y)
{
    POINT pt;

    pt.x = x;
    pt.y = y;
    for (int item = 0; item < 3; item++) {
        RECT rc = menu_item_rect(item);

        if (PtInRect(&rc, pt))
            return item;
    }
    return -1;
}

/* 功能：隐藏规则上下文菜单（若已创建）。 */
static void menu_hide(void)
{
    if (g_menu_window != NULL)
        ShowWindow(g_menu_window, SW_HIDE);
}

/* 功能：按需创建规则上下文菜单弹窗（工具窗口、圆角区域）并保存窗口句柄。 */
static void menu_ensure(void)
{
    HRGN region;

    if (g_menu_window != NULL)
        return;
    if (!ensure_popup_class(PF_UI_MENU_CLASS, menu_window_proc, &g_menu_class))
        return;
    g_menu_window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                    PF_UI_MENU_CLASS, L"", WS_POPUP, 0, 0,
                                    pf_ui_px(176), pf_ui_px(114), g_window, NULL,
                                    GetModuleHandleW(NULL), NULL);
    if (g_menu_window == NULL)
        return;
    region = CreateRoundRectRgn(0, 0, pf_ui_px(176) + 1, pf_ui_px(114) + 1,
                                pf_ui_px(8), pf_ui_px(8));
    SetWindowRgn(g_menu_window, region, TRUE);
}

/* 功能：在指定屏幕坐标打开规则上下文菜单，并调整位置避免超出显示器工作区。 */
static void menu_open(int row, int screen_x, int screen_y)
{
    RECT work;
    int width = pf_ui_px(176);
    int height = pf_ui_px(114);
    MONITORINFO info;
    HMONITOR monitor;

    menu_ensure();
    if (g_menu_window == NULL)
        return;
    g_menu_row = row;
    g_menu_hover = -1;
    g_menu_pressed = -1;

    monitor = MonitorFromPoint((POINT){screen_x, screen_y},
                               MONITOR_DEFAULTTONEAREST);
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(monitor, &info))
        work = info.rcWork;
    else
        work = (RECT){0, 0, GetSystemMetrics(SM_CXSCREEN),
                      GetSystemMetrics(SM_CYSCREEN)};
    if (screen_x + width > work.right)
        screen_x = work.right - width;
    if (screen_y + height > work.bottom)
        screen_y = screen_y - height;
    if (screen_x < work.left)
        screen_x = work.left;
    if (screen_y < work.top)
        screen_y = work.top;

    SetWindowPos(g_menu_window, HWND_TOPMOST, screen_x, screen_y, width,
                 height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(g_menu_window, NULL, FALSE);
}

/* 功能：执行上下文菜单项对应的操作：启用/停止规则、删除规则或编辑规则。 */
static void menu_activate(int item)
{
    int row = g_menu_row;
    int enabled = row >= 0 && row < g_snap.rule_total
                      ? g_snap.rules[row].enabled
                      : 0;

    menu_hide();
    if (item == 0)
        ui_rule_toggle(row, !enabled);
    else if (item == 1)
        ui_rule_delete(row);
    else if (item == 2)
        ui_rule_dialog_open(row);
}

/* 功能：规则上下文菜单的窗口过程：绘制三个菜单项并处理悬停、按下与选择。 */
static LRESULT CALLBACK menu_window_proc(HWND window, UINT message,
                                         WPARAM wparam, LPARAM lparam)
{
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        RECT client;
        pf_ui_buffer buffer;
        int enabled = g_menu_row >= 0 && g_menu_row < g_snap.rule_total
                          ? g_snap.rules[g_menu_row].enabled
                          : 0;
        int online = app_online();

        BeginPaint(window, &ps);
        GetClientRect(window, &client);
        if (pf_ui_buffer_begin(ps.hdc, &client, pf_theme_cur.bg_soft, &buffer)) {
            RECT rc = client;

            InflateRect(&rc, -1, -1);
            pf_ui_round(buffer.dc, rc, pf_ui_px(8), pf_theme_cur.panel_2,
                        pf_theme_cur.line_hover);
            for (int item = 0; item < 3; item++) {
                RECT row = menu_item_rect(item);
                RECT text_rc;
                int disabled = (item == 0 && !online);
                COLORREF color = item == 1 ? pf_theme_cur.red
                                           : pf_theme_cur.text;

                if (g_menu_hover == item && !disabled)
                    pf_ui_round(buffer.dc, row, pf_ui_px(5),
                                pf_theme_cur.panel_hover, PF_COLOR_NONE);
                if (disabled)
                    color = pf_theme_cur.faint;
                text_rc = row;
                text_rc.left += pf_ui_px(12);
                pf_ui_text(buffer.dc, pf_theme_cur.body_sm, color,
                           item == 0 ? (enabled ? L"停止规则" : L"启动规则")
                                     : (item == 1 ? L"删除规则" : L"编辑规则"),
                           text_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE |
                                        DT_NOPREFIX);
            }
            pf_ui_buffer_end(&buffer, &client);
        }
        EndPaint(window, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        int hover = -1;
        RECT rc;

        for (int item = 0; item < 3; item++) {
            POINT pt;

            pt.x = GET_X_LPARAM(lparam);
            pt.y = GET_Y_LPARAM(lparam);
            rc = menu_item_rect(item);
            if (PtInRect(&rc, pt))
                hover = item;
        }
        if (hover != g_menu_hover) {
            g_menu_hover = hover;
            InvalidateRect(window, NULL, FALSE);
        }
        {
            TRACKMOUSEEVENT track;

            track.cbSize = sizeof(track);
            track.dwFlags = TME_LEAVE;
            track.hwndTrack = window;
            track.dwHoverTime = 0;
            TrackMouseEvent(&track);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g_menu_hover = -1;
        InvalidateRect(window, NULL, FALSE);
        return 0;
    case WM_MOUSEACTIVATE:
        /* Keep the popup inert so the click that selects an item reaches us
           instead of being consumed by an activation change. */
        return MA_NOACTIVATE;
    case WM_LBUTTONDOWN:
        g_menu_pressed = menu_item_at(GET_X_LPARAM(lparam),
                                      GET_Y_LPARAM(lparam));
        return 0;
    case WM_LBUTTONUP: {
        int item = menu_item_at(GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));

        if (g_menu_pressed == item && item >= 0)
            menu_activate(item);
        g_menu_pressed = -1;
        return 0;
    }
    case WM_DESTROY:
        g_menu_window = NULL;
        return 0;
    default:
        return DefWindowProcW(window, message, wparam, lparam);
    }
}

/* ---------------------------------------------------------------- */
/* Server address history dropdown                                  */
/* ---------------------------------------------------------------- */

/* 功能：返回服务器地址下拉列表每一项的高度（物理像素）。 */
static int host_popup_item_height(void)
{
    return pf_ui_px(32);
}

/* 功能：计算服务器地址下拉列表第 item 项的客户区矩形。 */
static RECT host_popup_item_rect(int item)
{
    RECT client;
    RECT rc;

    GetClientRect(g_host_popup, &client);
    rc.left = pf_ui_px(6);
    rc.right = client.right - pf_ui_px(6);
    rc.top = pf_ui_px(6) + item * host_popup_item_height();
    rc.bottom = rc.top + host_popup_item_height();
    return rc;
}

/* 功能：返回服务器地址下拉列表中坐标命中的项索引；未命中返回 -1。 */
static int host_popup_item_at(int x, int y)
{
    POINT pt = {x, y};

    for (int i = 0; i < g_host_history_count; i++) {
        RECT rc = host_popup_item_rect(i);

        if (PtInRect(&rc, pt))
            return i;
    }
    return -1;
}

/* 功能：隐藏服务器地址下拉列表（若已创建）。 */
static void host_popup_hide(void)
{
    if (g_host_popup != NULL)
        ShowWindow(g_host_popup, SW_HIDE);
}

/* 功能：选择历史条目：恢复该地址对应的端口、认证方式、私钥或密码并关闭下拉列表。 */
static void host_popup_activate(int item)
{
    unsigned sync = pf_ui_host_select_sync();

    if (item >= 0 && item < g_host_history_count) {
        const pf_host_history_entry *entry = &g_host_history[item];
        wchar_t password[512];

        wcscpy(g_host, entry->host);
        _snwprintf(g_port, 8, L"%u",
                   (unsigned)(entry->port != 0 ? entry->port : 22));
        g_port[7] = L'\0';
        wcscpy(g_key, entry->key_path);
        g_auth = entry->auth_mode == PF_AUTH_PASSWORD
                     ? PF_AUTH_PASSWORD
                     : PF_AUTH_KEY;
        password[0] = L'\0';
        pf_app_get_host_password(item, password,
                                 sizeof(password) / sizeof(password[0]));
        wcscpy(g_password, password);
        SecureZeroMemory(password, sizeof(password));
        g_focus = FIELD_HOST;
        for (int field = FIELD_HOST; field < FIELD_COUNT; field++) {
            g_anchor[field] = g_caret[field] = (int)wcslen(field_text(field));
            g_field_scroll[field] = 0;
        }
        field_reset_blink();
    }
    host_popup_hide();
    if (sync & PF_UI_SYNC_RAIL)
        InvalidateRect(g_window, &g_layout.rail_card1, FALSE);
    if (sync & PF_UI_SYNC_HERO)
        InvalidateRect(g_window, &g_layout.hero, FALSE);
}

/* 功能：用方向键在服务器地址历史项之间移动悬停高亮。 */
static void host_popup_step(int dir)
{
    int count = g_host_history_count;

    if (count <= 0)
        return;
    if (g_host_popup_hover < 0)
        g_host_popup_hover = dir > 0 ? 0 : count - 1;
    else
        g_host_popup_hover = (g_host_popup_hover + dir + count) % count;
    InvalidateRect(g_host_popup, NULL, FALSE);
}

/* 功能：服务器地址下拉列表的窗口过程：绘制历史地址并处理悬停、按下与选择。 */
static LRESULT CALLBACK host_popup_proc(HWND window, UINT message,
                                        WPARAM wparam, LPARAM lparam)
{
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        RECT client;
        pf_ui_buffer buffer;

        BeginPaint(window, &ps);
        GetClientRect(window, &client);
        if (pf_ui_buffer_begin(ps.hdc, &client, pf_theme_cur.bg_soft, &buffer)) {
            RECT rc = client;

            InflateRect(&rc, -1, -1);
            pf_ui_round(buffer.dc, rc, pf_ui_px(8), pf_theme_cur.panel_2,
                        pf_theme_cur.line_hover);
            if (g_host_history_count == 0) {
                RECT row = host_popup_item_rect(0);
                row.left += pf_ui_px(12);
                pf_ui_text(buffer.dc, pf_theme_cur.body_sm,
                           pf_theme_cur.faint, L"暂无已记录地址", row,
                           DT_LEFT | DT_VCENTER | DT_SINGLELINE |
                               DT_NOPREFIX);
            } else {
                for (int item = 0; item < g_host_history_count; item++) {
                    RECT row = host_popup_item_rect(item);
                    RECT text_rc = row;
                    int hot = g_host_popup_hover == item;

                    if (hot)
                        pf_ui_round(buffer.dc, row, pf_ui_px(5),
                                    pf_theme_cur.panel_hover, PF_COLOR_NONE);
                    text_rc.left += pf_ui_px(12);
                    text_rc.right -= pf_ui_px(10);
                    pf_ui_text(buffer.dc, pf_theme_cur.body_sm,
                               hot ? pf_theme_cur.text : pf_theme_cur.muted,
                               g_host_history[item].host, text_rc,
                               DT_LEFT | DT_VCENTER | DT_SINGLELINE |
                                   DT_END_ELLIPSIS | DT_NOPREFIX);
                }
            }
            pf_ui_buffer_end(&buffer, &client);
        }
        EndPaint(window, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        int hover = host_popup_item_at(GET_X_LPARAM(lparam),
                                       GET_Y_LPARAM(lparam));
        TRACKMOUSEEVENT track;

        if (hover != g_host_popup_hover) {
            g_host_popup_hover = hover;
            InvalidateRect(window, NULL, FALSE);
        }
        track.cbSize = sizeof(track);
        track.dwFlags = TME_LEAVE;
        track.hwndTrack = window;
        track.dwHoverTime = 0;
        TrackMouseEvent(&track);
        return 0;
    }
    case WM_MOUSELEAVE:
        g_host_popup_hover = -1;
        InvalidateRect(window, NULL, FALSE);
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_LBUTTONDOWN:
        g_host_popup_pressed = host_popup_item_at(GET_X_LPARAM(lparam),
                                                  GET_Y_LPARAM(lparam));
        return 0;
    case WM_LBUTTONUP: {
        int item = host_popup_item_at(GET_X_LPARAM(lparam),
                                      GET_Y_LPARAM(lparam));
        int pressed = g_host_popup_pressed;

        g_host_popup_pressed = -1;
        if (pressed >= 0 && pressed == item)
            host_popup_activate(item);
        else
            host_popup_hide();
        return 0;
    }
    case WM_DESTROY:
        g_host_popup = NULL;
        return 0;
    default:
        return DefWindowProcW(window, message, wparam, lparam);
    }
}

/* 功能：在服务器地址输入框下方（空间不足时上方）打开历史地址下拉列表。 */
static void host_popup_show(void)
{
    RECT field = g_field_rect[FIELD_HOST];
    RECT work;
    POINT tl;
    int count = g_host_history_count > 0 ? g_host_history_count : 1;
    int width;
    int height;
    int x, y;
    HMONITOR monitor;
    MONITORINFO info;
    HRGN region;

    if (g_host_popup == NULL) {
        if (!ensure_popup_class(PF_UI_HOST_CLASS, host_popup_proc,
                                &g_host_popup_class))
            return;
        g_host_popup = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                       PF_UI_HOST_CLASS, L"", WS_POPUP, 0, 0,
                                       pf_ui_px(180), pf_ui_px(44), g_window,
                                       NULL, GetModuleHandleW(NULL), NULL);
        if (g_host_popup == NULL)
            return;
    }
    if (IsRectEmpty(&field))
        return;
    width = field.right - field.left;
    if (width < pf_ui_px(180))
        width = pf_ui_px(180);
    height = pf_ui_px(12) + count * host_popup_item_height();
    tl.x = field.left;
    tl.y = field.bottom + pf_ui_px(2);
    ClientToScreen(g_window, &tl);

    monitor = MonitorFromPoint(tl, MONITOR_DEFAULTTONEAREST);
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(monitor, &info))
        work = info.rcWork;
    else
        work = (RECT){0, 0, GetSystemMetrics(SM_CXSCREEN),
                      GetSystemMetrics(SM_CYSCREEN)};
    x = tl.x;
    y = tl.y;
    if (y + height > work.bottom)
        y = tl.y - height - pf_ui_px(4);
    if (x + width > work.right)
        x = work.right - width;
    if (x < work.left)
        x = work.left;
    if (y < work.top)
        y = work.top;

    g_host_popup_hover = -1;
    g_host_popup_pressed = -1;
    SetWindowPos(g_host_popup, HWND_TOPMOST, x, y, width, height,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    region = CreateRoundRectRgn(0, 0, width + 1, height + 1,
                                pf_ui_px(8), pf_ui_px(8));
    if (region != NULL)
        SetWindowRgn(g_host_popup, region, TRUE);
    InvalidateRect(g_host_popup, NULL, FALSE);
}

/* 功能：切换服务器地址下拉列表的显示状态。 */
static void host_popup_toggle(void)
{
    if (g_host_popup != NULL && IsWindowVisible(g_host_popup))
        host_popup_hide();
    else
        host_popup_show();
}

/* ---------------------------------------------------------------- */
/* Close confirmation                                               */
/* ---------------------------------------------------------------- */

enum {
    CLOSE_HIT_NONE = -1,
    CLOSE_HIT_TRAY = 0,
    CLOSE_HIT_QUIT,
    CLOSE_HIT_CANCEL,
    CLOSE_HIT_COUNT
};

static HWND g_close_window;
static int g_close_class;
static int g_close_hover = CLOSE_HIT_NONE;
static int g_close_pressed = CLOSE_HIT_NONE;
static int g_close_result;
static int g_close_online;

/* 功能：计算退出确认对话框第 item 个按钮的矩形。 */
static RECT close_button_rect(int item)
{
    RECT client;
    int pad = pf_ui_px(18);
    int gap = pf_ui_px(8);
    int width;

    GetClientRect(g_close_window, &client);
    width = (client.right - pad * 2 - gap * (CLOSE_HIT_COUNT - 1)) /
            CLOSE_HIT_COUNT;
    rect_set(&client, pad + item * (width + gap),
             client.bottom - pf_ui_px(18) - pf_ui_px(34),
             pad + item * (width + gap) + width, client.bottom - pf_ui_px(18));
    return client;
}

/* 功能：把客户区坐标转换为退出确认按钮索引，未命中返回 CLOSE_HIT_NONE。 */
static int close_button_at(int x, int y)
{
    POINT pt = {x, y};

    for (int item = 0; item < CLOSE_HIT_COUNT; item++) {
        RECT rc = close_button_rect(item);

        if (PtInRect(&rc, pt))
            return item;
    }
    return CLOSE_HIT_NONE;
}

/* 功能：退出确认对话框的窗口过程：绘制提示与三个按钮，处理点击和 Esc 取消。 */
static LRESULT CALLBACK close_window_proc(HWND window, UINT message,
                                          WPARAM wparam, LPARAM lparam)
{
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        pf_ui_buffer buffer;
        RECT client;

        BeginPaint(window, &ps);
        GetClientRect(window, &client);
        if (pf_ui_buffer_begin(ps.hdc, &client, pf_theme_cur.bg_soft, &buffer)) {
            RECT rc = client;
            RECT text;
            static const wchar_t *const labels[CLOSE_HIT_COUNT] = {
                L"最小化到托盘", L"断开并退出", L"取消"};
            static const pf_button_kind kinds[CLOSE_HIT_COUNT] = {
                PF_BUTTON_PRIMARY, PF_BUTTON_OUTLINE, PF_BUTTON_GHOST};

            InflateRect(&rc, -1, -1);
            pf_ui_round(buffer.dc, rc, pf_ui_px(12),
                        pf_theme_cur.panel_raised, pf_theme_cur.line_2);

            rect_set(&text, pf_ui_px(22), pf_ui_px(18), client.right - pf_ui_px(22),
                     pf_ui_px(46));
            pf_ui_text(buffer.dc, pf_theme_cur.body_semi, pf_theme_cur.text,
                       L"退出端口转发系统", text,
                       DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            rect_set(&text, pf_ui_px(22), pf_ui_px(50), client.right - pf_ui_px(22),
                     pf_ui_px(92));
            pf_ui_text(buffer.dc, pf_theme_cur.body_sm, pf_theme_cur.muted,
                       g_close_online
                           ? L"当前 SSH 会话仍在运行，请选择退出方式。"
                           : L"退出后将停止所有转发规则。",
                       text, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);

            for (int item = 0; item < CLOSE_HIT_COUNT; item++) {
                RECT btn = close_button_rect(item);
                pf_part_state part = PF_PART_NORMAL;

                if (g_close_pressed == item)
                    part = PF_PART_PRESSED;
                else if (g_close_hover == item)
                    part = PF_PART_HOVER;
                pf_ui_button(buffer.dc, btn, labels[item], kinds[item], part);
            }
            pf_ui_buffer_end(&buffer, &client);
        }
        EndPaint(window, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        int hover = close_button_at(GET_X_LPARAM(lparam),
                                    GET_Y_LPARAM(lparam));

        if (hover != g_close_hover) {
            g_close_hover = hover;
            InvalidateRect(window, NULL, FALSE);
        }
        {
            TRACKMOUSEEVENT track;

            track.cbSize = sizeof(track);
            track.dwFlags = TME_LEAVE;
            track.hwndTrack = window;
            track.dwHoverTime = 0;
            TrackMouseEvent(&track);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g_close_hover = CLOSE_HIT_NONE;
        InvalidateRect(window, NULL, FALSE);
        return 0;
    case WM_LBUTTONDOWN:
        g_close_pressed = close_button_at(GET_X_LPARAM(lparam),
                                          GET_Y_LPARAM(lparam));
        InvalidateRect(window, NULL, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        int item = close_button_at(GET_X_LPARAM(lparam),
                                   GET_Y_LPARAM(lparam));

        if (g_close_pressed == item && item != CLOSE_HIT_NONE) {
            g_close_result = item;
            DestroyWindow(window);
        }
        g_close_pressed = CLOSE_HIT_NONE;
        return 0;
    }
    case WM_KEYDOWN:
        if (wparam == VK_ESCAPE) {
            g_close_result = CLOSE_HIT_CANCEL;
            DestroyWindow(window);
        }
        return 0;
    case WM_DESTROY:
        g_close_window = NULL;
        return 0;
    default:
        return DefWindowProcW(window, message, wparam, lparam);
    }
}

/* 功能：以模态方式显示退出确认对话框，返回 CLOSE_HIT_TRAY、CLOSE_HIT_QUIT 或
   CLOSE_HIT_CANCEL；窗口已存在或创建失败时返回 0。 */
static int close_confirm(HWND owner)
{
    MSG msg;
    RECT main_rc;
    int width = pf_ui_px(420);
    int height = pf_ui_px(172);
    int x;
    int y;

    if (g_close_window != NULL)
        return 0;
    if (!ensure_popup_class(PF_UI_CLOSE_CLASS, close_window_proc,
                            &g_close_class))
        return 0;
    g_close_result = 0;
    g_close_hover = CLOSE_HIT_NONE;
    g_close_pressed = CLOSE_HIT_NONE;
    g_close_online = app_online();

    GetWindowRect(owner, &main_rc);
    x = main_rc.left + ((main_rc.right - main_rc.left) - width) / 2;
    y = main_rc.top + ((main_rc.bottom - main_rc.top) - height) / 2;
    g_close_window = CreateWindowExW(WS_EX_TOOLWINDOW, PF_UI_CLOSE_CLASS,
                                     L"退出", WS_POPUP, x, y, width, height,
                                     owner, NULL, GetModuleHandleW(NULL),
                                     NULL);
    if (g_close_window == NULL)
        return 0;
    {
        HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1,
                                         pf_ui_px(12), pf_ui_px(12));

        SetWindowRgn(g_close_window, region, TRUE);
    }
    ShowWindow(g_close_window, SW_SHOWNORMAL);
    UpdateWindow(g_close_window);
    SetForegroundWindow(g_close_window);
    SetFocus(g_close_window);
    EnableWindow(owner, FALSE);

    while (g_close_window != NULL) {
        BOOL got = GetMessageW(&msg, NULL, 0, 0);

        if (got <= 0) {
            if (got == 0)
                PostQuitMessage((int)msg.wParam);
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (g_close_window != NULL)
        DestroyWindow(g_close_window);
    EnableWindow(owner, TRUE);
    SetForegroundWindow(owner);
    InvalidateRect(owner, NULL, FALSE);
    return g_close_result;
}

/* 功能：执行一次点击释放动作：根据命中的控件切换页签/开关、发起连接或打开对话框等。 */
static void ui_click_release(pf_hit_id id)
{
    switch (id) {
    case HIT_AUTH_KEY:
        g_auth = PF_AUTH_KEY;
        g_focus = FIELD_NONE;
        break;
    case HIT_AUTH_PASS:
        g_auth = PF_AUTH_PASSWORD;
        g_focus = FIELD_NONE;
        break;
    case HIT_BROWSE:
        ui_browse_key();
        break;
    case HIT_EYE:
        g_pass_visible = !g_pass_visible;
        g_focus = FIELD_PASSWORD;
        field_reset_blink();
        break;
    case HIT_HOST_DROPDOWN:
        host_popup_toggle();
        break;
    case HIT_CONNECT:
        ui_primary_action();
        break;
    case HIT_PAGE_SETTINGS:
        g_rule_tab = 6;
        g_terminal_focus = 0;
        g_focus = FIELD_NONE;
        g_socks_focus = SOCKS_FIELD_NONE;
        layout_window();
        break;
    case HIT_SET_AUTOSTART:
    case HIT_SET_MINIMIZE:
    case HIT_SET_RECONNECT:
    case HIT_SET_THEME0:
    case HIT_SET_THEME1:
    case HIT_SET_THEME2:
        ui_toggle_setting(id);
        break;
    case HIT_TERM_CONNECTION:
        ui_terminal_primary_action();
        break;
    case HIT_TERM_HIGHLIGHT:
        g_term_highlight = !g_term_highlight;
        ui_save_settings();
        break;
    case HIT_TERM_SCHEME:
        g_term_scheme = (g_term_scheme + 1) % 2;
        ui_save_settings();
        break;
    case HIT_TERM_INIT_COLORS:
        ui_terminal_init_colors();
        break;
    case HIT_TERM_FONT:
        terminal_choose_font();
        break;
    case HIT_PAGE_SFTP:
        g_rule_tab = 3;
        g_terminal_focus = 0;
        layout_window();
        break;
    case HIT_PAGE_FORWARD:
        g_rule_tab = g_last_rule_tab;
        g_terminal_focus = 0;
        layout_window();
        break;
    case HIT_RULE_TAB_FORWARD:
        g_rule_tab = 0;
        g_forward_dir = 0;
        g_last_rule_tab = 0;
        g_rule_scroll = 0;
        break;
    case HIT_RULE_TAB_LOCAL:
        g_rule_tab = 0;
        g_forward_dir = 1;
        g_last_rule_tab = 0;
        g_rule_scroll = 0;
        break;
    case HIT_RULE_TAB_SOCKS:
        g_rule_tab = 1;
        g_last_rule_tab = 1;
        g_rule_scroll = 0;
        break;
    case HIT_RULE_TAB_TERM:
        g_rule_tab = 2;
        g_rule_scroll = 0;
        layout_window();
        terminal_schedule_resize();
        break;
    case HIT_RULE_ADD:
    case HIT_RULE_ADD_EMPTY:
        ui_rule_dialog_open(-1);
        break;
    case HIT_RULE_TOGGLE:
        if (g_click_index >= 0 && g_click_index < g_snap.rule_total)
            ui_rule_toggle(g_click_index,
                           !g_snap.rules[g_click_index].enabled);
        break;
    case HIT_RULE_DELETE:
        ui_rule_delete(g_click_index);
        break;
    case HIT_HERO_START:
        ui_rule_set_all(1);
        break;
    case HIT_HERO_STOP:
        ui_rule_set_all(0);
        break;
    case HIT_LOG_FILTER:
        if (g_click_index >= LOG_FILTER_ALL &&
            g_click_index <= LOG_FILTER_ERROR) {
            static const char *const names[4] = {"全部", "连接", "规则",
                                                 "错误"};

            g_log_filter = g_click_index;
            g_log_offset = 0;
            g_log_autoscroll = 1;
            g_log_matches_dirty = 1;
            pf_log_write(PF_LOG_INFO, "日志过滤：%s",
                         names[g_click_index]);
        }
        break;
    case HIT_LOG_AUTOSCROLL:
        g_log_autoscroll = !g_log_autoscroll;
        if (g_log_autoscroll)
            g_log_offset = 0;
        pf_log_write(PF_LOG_INFO, g_log_autoscroll ? "自动滚动已恢复"
                                                   : "自动滚动已暂停");
        break;
    case HIT_LOG_CLEAR:
        free_log();
        pf_log_write(PF_LOG_INFO, "已清空日志");
        break;
    case HIT_LOG_COPY:
        if (ui_log_copy())
            toast_show(L"会话日志已复制到剪贴板", 0, 0, NULL, 0);
        else
            pf_log_write(PF_LOG_WARN, "没有可复制的日志");
        break;
    case HIT_PAGE_LOGS:
        g_rule_tab = 5;
        g_terminal_focus = 0;
        layout_window();
        break;
    case HIT_PAGE_SOCKS_SERVER:
        g_rule_tab = 4;
        g_terminal_focus = 0;
        g_focus = FIELD_NONE;
        g_socks_focus = SOCKS_FIELD_NONE;
        layout_window();
        break;
    case HIT_SOCKS_EXIT_SSH:
        g_socks_exit = 0;
        break;
    case HIT_SOCKS_EXIT_DIRECT:
        g_socks_exit = 1;
        break;
    case HIT_SOCKS_AUTH:
        g_socks_auth = !g_socks_auth;
        if (g_socks_auth)
            socks_focus_field(SOCKS_FIELD_USER);
        else if (g_socks_focus == SOCKS_FIELD_USER || g_socks_focus == SOCKS_FIELD_PASS)
            socks_focus_field(SOCKS_FIELD_NONE);
        break;
    case HIT_SOCKS_ENABLE:
        g_socks_enabled = !g_socks_enabled;
        break;
    case HIT_SOCKS_APPLY:
        socks_page_apply();
        break;
    default:
        break;
    }
    InvalidateRect(g_window, NULL, FALSE);
}

/* 功能：判断命中项是否属于规则/设置页区域（用于决定重绘区域）。 */
static int hit_in_rules(pf_hit_id id)
{
    return id == HIT_RULE_TAB_FORWARD || id == HIT_RULE_TAB_LOCAL ||
           id == HIT_RULE_TAB_SOCKS ||
           id == HIT_RULE_TAB_TERM || id == HIT_RULE_ADD ||
           id == HIT_RULE_ADD_EMPTY ||
           id == HIT_RULE_TOGGLE || id == HIT_RULE_DELETE ||
           id == HIT_TERM_CMD || id == HIT_TERM_CONNECTION ||
           id == HIT_TERM_FONT || id == HIT_TERM_HIGHLIGHT ||
           id == HIT_TERM_SCHEME || id == HIT_TERM_INIT_COLORS ||
           id == HIT_PAGE_SOCKS_SERVER || id == HIT_SOCKS_EXIT_SSH ||
           id == HIT_SOCKS_EXIT_DIRECT || id == HIT_SOCKS_AUTH ||
           id == HIT_SOCKS_ENABLE || id == HIT_SOCKS_APPLY ||
           id == HIT_SOCKS_FIELD_BIND || id == HIT_SOCKS_FIELD_PORT ||
           id == HIT_SOCKS_FIELD_USER || id == HIT_SOCKS_FIELD_PASS ||
           id == HIT_SOCKS_FIELD_ALLOW ||
           (id >= HIT_SET_AUTOSTART && id <= HIT_SET_THEME2);
}

/* 功能：判断命中项是否属于日志控制栏区域（用于决定重绘区域）。 */
static int hit_in_console(pf_hit_id id)
{
    return id == HIT_LOG_FILTER || id == HIT_LOG_AUTOSCROLL ||
           id == HIT_LOG_CLEAR || id == HIT_LOG_COPY;
}

/* 功能：使拥有该命中项悬停状态的区域失效以便重绘。页签栏不在 g_layout.rules 内，
   因此页签和规则页签虽同为页签却使用不同区域。 */
static void hover_invalidate(pf_hit_id id)
{
    if (id == HIT_NONE)
        return;
    if (id == HIT_PAGE_FORWARD || id == HIT_RULE_TAB_TERM ||
             id == HIT_PAGE_SFTP || id == HIT_PAGE_LOGS ||
             id == HIT_PAGE_SOCKS_SERVER || id == HIT_PAGE_SETTINGS)
        InvalidateRect(g_window, &g_layout.page_tabs, FALSE);
    else if (id == HIT_HERO_START || id == HIT_HERO_STOP)
        InvalidateRect(g_window, &g_layout.hero, FALSE);
    else if (hit_in_rules(id))
        InvalidateRect(g_window, &g_layout.rules, FALSE);
    else if (hit_in_console(id))
        InvalidateRect(g_window, &g_layout.console, FALSE);
    else if (hit_is_field(id) || id == HIT_HOST_DROPDOWN ||
             id == HIT_AUTH_KEY || id == HIT_AUTH_PASS ||
             id == HIT_BROWSE || id == HIT_EYE || id == HIT_CONNECT)
        InvalidateRect(g_window, &g_layout.rail_card1, FALSE);
}

/* 功能：让键盘焦点所在的按钮走与鼠标点击相同的处理路径。 */
static void ui_kb_activate(void)
{
    if (!kb_focus_visible())
        return;
    g_click_index = g_kb_focus_index;
    ui_click_release(g_kb_focus);
}

/* 功能：把终端回滚位置设为指定偏移（限制在有效范围内）并重绘终端区域。 */
static void ui_terminal_scroll_to(int offset)
{
    pf_terminal_info info;
    int maximum = g_terminal ? pf_terminal_scrollback_count(g_terminal) : 0;
    if (g_terminal && pf_terminal_get_info(g_terminal, &info) == 0 && info.alternate_screen)
        maximum = 0;
    if (offset < 0) offset = 0;
    if (offset > maximum) offset = maximum;
    g_term_scroll = offset;
    pf_terminal_set_scrollback_offset(g_terminal, offset);
    InvalidateRect(g_window, &g_layout.rules_body, FALSE);
}

/* 功能：处理主窗口鼠标按下：识别会话面板、滚动条、输入框或终端区域，开始拖动或选择。 */
static void ui_mouse_down(int x, int y)
{
    pf_hit_id id;

    SetFocus(g_window);
    id = hit_find_ex(x, y, &g_click_index);

    /* The clicked control keeps the keyboard focus, but the ring only shows
       once Tab has been used, the way native buttons behave. */
    if (g_kb_cues) {
        g_kb_cues = 0;
        kb_invalidate_hit(g_kb_focus, g_kb_focus_index);
    }
    if (kb_hit_is_stop(id)) {
        g_kb_focus = id;
        g_kb_focus_index = g_click_index;
    } else {
        g_kb_focus = HIT_NONE;
        g_kb_focus_index = -1;
    }

    if (g_menu_window != NULL)
        menu_hide();
    if (id != HIT_HOST_DROPDOWN && g_host_popup != NULL &&
        IsWindowVisible(g_host_popup))
        host_popup_hide();

    g_session_focus = PtInRect(&g_session_view, (POINT){x, y}) ||
                      PtInRect(&g_session_scroll_track, (POINT){x, y});
    ui_invalidate(&g_layout.session_details);
    if (g_session_focus) {
        g_focus = FIELD_NONE;
        g_socks_focus = SOCKS_FIELD_NONE;
        g_terminal_focus = 0;
        g_pressed = HIT_NONE;
        ui_invalidate(&g_layout.rail_card1);
        if (g_session_scroll_max > 0 &&
            PtInRect(&g_session_scroll_track, (POINT){x, y})) {
            if (PtInRect(&g_session_scroll_thumb, (POINT){x, y})) {
                g_session_scroll_drag = 1;
                g_session_scroll_grab = y - g_session_scroll_thumb.top;
                SetCapture(g_window);
            } else {
                int page = max(pf_ui_px(16),
                               g_session_view.bottom - g_session_view.top - pf_ui_px(16));
                g_session_scroll += y < g_session_scroll_thumb.top ? -page : page;
                g_session_scroll = clamp_int(g_session_scroll, 0, g_session_scroll_max);
            }
        }
        return;
    }

    if (g_rule_tab < 2 &&
        PtInRect(&g_rule_scroll_track, (POINT){x, y})) {
        int count = rule_filtered_count();
        int maximum = count - g_rule_visible;
        int track_h = g_rule_scroll_track.bottom - g_rule_scroll_track.top;
        int thumb_h = g_rule_scroll_thumb.bottom - g_rule_scroll_thumb.top;
        g_focus = FIELD_NONE;
        g_socks_focus = SOCKS_FIELD_NONE;
        if (maximum <= 0 || track_h <= thumb_h)
            return;
        if (PtInRect(&g_rule_scroll_thumb, (POINT){x, y})) {
            g_rule_scroll_drag = 1;
            g_rule_scroll_grab = y - g_rule_scroll_thumb.top;
            SetCapture(g_window);
        } else {
            int page = g_rule_visible > 1 ? g_rule_visible - 1 : 1;
            g_rule_scroll += y < g_rule_scroll_thumb.top ? -page : page;
            g_rule_scroll = clamp_int(g_rule_scroll, 0, maximum);
            InvalidateRect(g_window, &g_layout.rules_body, FALSE);
        }
        return;
    }
    if (g_rule_tab == 4 && g_socks_scroll_max > 0 &&
        PtInRect(&g_socks_scroll_track, (POINT){x, y})) {
        int track_h = g_socks_scroll_track.bottom - g_socks_scroll_track.top;
        int thumb_h = g_socks_scroll_thumb.bottom - g_socks_scroll_thumb.top;
        g_focus = FIELD_NONE;
        g_socks_focus = SOCKS_FIELD_NONE;
        if (track_h <= thumb_h)
            return;
        if (PtInRect(&g_socks_scroll_thumb, (POINT){x, y})) {
            g_socks_scroll_drag = 1;
            g_socks_scroll_grab = y - g_socks_scroll_thumb.top;
            SetCapture(g_window);
        } else {
            int page = g_socks_scroll_view.bottom - g_socks_scroll_view.top;
            g_socks_scroll += y < g_socks_scroll_thumb.top ? -page : page;
            g_socks_scroll = clamp_int(g_socks_scroll, 0, g_socks_scroll_max);
            InvalidateRect(g_window, &g_layout.rules, FALSE);
        }
        return;
    }

    if (g_rule_tab == 4) {
        int field = socks_field_from_hit(id);

        if (field != SOCKS_FIELD_NONE) {
            if (g_focus != FIELD_NONE) {
                g_focus = FIELD_NONE;
                InvalidateRect(g_window, &g_layout.rail_card1, FALSE);
            }
            g_terminal_focus = 0;
            socks_focus_field(field);
            g_pressed = HIT_NONE;
            return;
        }
        g_socks_focus = SOCKS_FIELD_NONE;
    }

    if (g_rule_tab == 2 &&
        PtInRect(&g_term_scroll_track, (POINT){x,y})) {
        int maximum = g_terminal ? pf_terminal_scrollback_count(g_terminal) : 0;
        pf_terminal_info info;
        g_terminal_focus = 1;
        g_focus = FIELD_NONE;
        if (!maximum || !g_terminal ||
            pf_terminal_get_info(g_terminal, &info) != 0 || info.alternate_screen)
            return;
        if (PtInRect(&g_term_scroll_thumb, (POINT){x,y})) {
            g_term_scroll_drag = 1;
            g_term_scroll_grab = y - g_term_scroll_thumb.top;
            SetCapture(g_window);
        } else {
            int page = g_term_visible > 1 ? g_term_visible - 1 : 1;
            ui_terminal_scroll_to(g_term_scroll + (y < g_term_scroll_thumb.top ? page : -page));
        }
        return;
    }
    if (id == HIT_TERM_CMD) {
        g_terminal_focus = 1;
        g_term_cursor_on = 1;
        g_focus = FIELD_NONE;
        ui_terminal_clear_selection();
        if (g_terminal) {
            ui_terminal_selection_point(x, y, &g_term_anchor_row, &g_term_anchor_col);
            g_term_end_row = g_term_anchor_row;
            g_term_end_col = g_term_anchor_col;
            g_term_selecting = 1;
            SetCapture(g_window);
        }
        g_pressed = HIT_NONE;
        InvalidateRect(g_window, &g_layout.rules_body, FALSE);
        return;
    }
    if (hit_is_field(id)) {
        g_focus = hit_to_field(id);
        field_click(g_focus, x, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
        g_field_drag = g_focus;
        SetCapture(g_window);
        g_pressed = HIT_NONE;
        if (g_terminal_focus) {
            g_terminal_focus = 0;
            g_term_cursor_on = 0;
            InvalidateRect(g_window, &g_layout.rules_body, FALSE);
        }
        InvalidateRect(g_window, &g_layout.rail_card1, FALSE);
        return;
    }

    if (g_terminal_focus) {
        g_terminal_focus = 0;
        g_term_cursor_on = 0;
        InvalidateRect(g_window, &g_layout.rules_body, FALSE);
    }
    if (g_focus != FIELD_NONE) {
        g_focus = FIELD_NONE;
        InvalidateRect(g_window, &g_layout.rail_card1, FALSE);
    }
    g_pressed = id;
    if (id != HIT_NONE)
        SetCapture(g_window);
}

/* 功能：处理主窗口鼠标释放：结束拖动/选择，若在同一控件上释放则触发点击动作。 */
static void ui_mouse_up(int x, int y)
{
    pf_hit_id id = hit_find(x, y);

    g_term_scroll_drag = 0;
    g_rule_scroll_drag = 0;
    g_socks_scroll_drag = 0;
    g_session_scroll_drag = 0;
    ui_invalidate(&g_layout.session_details);
    g_field_drag = FIELD_NONE;
    if (g_term_selecting) {
        ui_terminal_selection_point(x, y, &g_term_end_row, &g_term_end_col);
        g_term_selected |= g_term_end_row != g_term_anchor_row ||
                           g_term_end_col != g_term_anchor_col;
        g_term_selecting = 0;
    }
    if (GetCapture() == g_window)
        ReleaseCapture();
    if (g_pressed != HIT_NONE && g_pressed == id)
        ui_click_release(id);
    g_pressed = HIT_NONE;
    if (hit_in_rules(id))
        InvalidateRect(g_window, &g_layout.rules, FALSE);
    else
        InvalidateRect(g_window, &g_layout.rail_card1, FALSE);
}

/* 功能：定时轮询应用快照并刷新界面：同步会话/规则/SOCKS 状态、采样速率并更新托盘。 */
static void ui_poll(void)
{
    pf_app_snapshot next;
    pf_app_state previous;
    char previous_detail[512];
    unsigned previous_seq;
    int previous_rows;
    int hero_changed;
    int details_changed;
    int socks_changed;

    ui_ensure_loaded();
    previous = g_snap.state;
    previous_seq = g_snap.rules_seq;
    previous_rows = g_snap.rule_total;
    snprintf(previous_detail, sizeof(previous_detail), "%s", g_snap.detail);
    pf_app_get_snapshot(&next);
    host_history_update(&next);
    if (g_snap.terminal_generation != next.terminal_generation) {
        ui_terminal_clear_selection();
        g_term_high_surrogate = 0;
        InvalidateRect(g_window, &g_layout.rules_body, FALSE);
    }
    details_changed = previous != next.state ||
        strcmp(g_snap.hostkey_fp, next.hostkey_fp) != 0 ||
        strcmp(g_snap.auth, next.auth) != 0 ||
        strcmp(g_snap.cipher, next.cipher) != 0 ||
        strcmp(g_snap.kex, next.kex) != 0;
    hero_changed = previous != next.state ||
        strcmp(previous_detail, next.detail) != 0 ||
        g_snap.rule_bound != next.rule_bound ||
        previous_rows != next.rule_total || g_snap.active != next.active;
    socks_changed =
        g_snap.socks_server_listening != next.socks_server_listening ||
        g_snap.socks_server_enabled != next.socks_server_enabled ||
        g_snap.socks_server_active != next.socks_server_active ||
        g_snap.socks_server_total != next.socks_server_total ||
        g_snap.socks_server_rejected != next.socks_server_rejected ||
        g_snap.socks_server_to_target != next.socks_server_to_target ||
        g_snap.socks_server_to_client != next.socks_server_to_client ||
        strcmp(g_snap.socks_server_detail, next.socks_server_detail) != 0;
    g_snap.state = next.state;
    g_snap.ssh_state = next.ssh_state;
    snprintf(g_snap.detail, sizeof(g_snap.detail), "%s", next.detail);
    snprintf(g_snap.hostkey_fp, sizeof(g_snap.hostkey_fp), "%s",
             next.hostkey_fp);
    snprintf(g_snap.auth, sizeof(g_snap.auth), "%s", next.auth);
    snprintf(g_snap.kex, sizeof(g_snap.kex), "%s", next.kex);
    snprintf(g_snap.cipher, sizeof(g_snap.cipher), "%s", next.cipher);
    snprintf(g_snap.mac, sizeof(g_snap.mac), "%s", next.mac);
    g_snap.connected_ms = next.connected_ms;
    g_snap.terminal_state = next.terminal_state;
    g_snap.terminal_ready = next.terminal_ready;
    g_snap.terminal_generation = next.terminal_generation;
    snprintf(g_snap.terminal_detail, sizeof(g_snap.terminal_detail), "%s", next.terminal_detail);
    g_snap.rule_total = next.rule_total;
    g_snap.rule_enabled = next.rule_enabled;
    g_snap.rule_bound = next.rule_bound;
    g_snap.active = next.active;
    g_snap.to_remote = next.to_remote;
    g_snap.to_local = next.to_local;
    memcpy(g_snap.rules, next.rules, sizeof(g_snap.rules));
    g_snap.rules_seq = next.rules_seq;
    g_snap.socks_bind_nonloopback = next.socks_bind_nonloopback;
    g_snap.legacy_migrated = next.legacy_migrated;
    g_snap.password_lost = next.password_lost;
    g_snap.auth_mode = next.auth_mode;
    snprintf(g_snap.user, sizeof(g_snap.user), "%s", next.user);
    g_snap.socks_server_enabled = next.socks_server_enabled;
    g_snap.socks_server_listening = next.socks_server_listening;
    g_snap.socks_server_exit = next.socks_server_exit;
    g_snap.socks_server_auth = next.socks_server_auth;
    snprintf(g_snap.socks_server_bind, sizeof(g_snap.socks_server_bind), "%s",
             next.socks_server_bind);
    g_snap.socks_server_port = next.socks_server_port;
    snprintf(g_snap.socks_server_user, sizeof(g_snap.socks_server_user), "%s",
             next.socks_server_user);
    snprintf(g_snap.socks_server_allow, sizeof(g_snap.socks_server_allow), "%s",
             next.socks_server_allow);
    g_snap.socks_server_has_password = next.socks_server_has_password;
    g_snap.socks_server_active = next.socks_server_active;
    g_snap.socks_server_total = next.socks_server_total;
    g_snap.socks_server_rejected = next.socks_server_rejected;
    g_snap.socks_server_to_target = next.socks_server_to_target;
    g_snap.socks_server_to_client = next.socks_server_to_client;
    snprintf(g_snap.socks_server_detail, sizeof(g_snap.socks_server_detail),
             "%s", next.socks_server_detail);

    if (previous != g_snap.state) {
        if (g_snap.state == PF_APP_FATAL ||
            (g_snap.state == PF_APP_RETRYING &&
             strcmp(previous_detail, g_snap.detail) != 0)) {
            wchar_t message[512];
            char utf8[512];

            ui_error_text(&g_snap, message,
                          sizeof(message) / sizeof(message[0]));
            if (pf_wide_to_utf8(message, utf8, sizeof(utf8)) == 0)
                pf_log_write(PF_LOG_WARN, "%s", utf8);
        }
        InvalidateRect(g_window, &g_layout.rail_card1, FALSE);
        InvalidateRect(g_window, &g_layout.status, FALSE);
    }

    if (g_rule_pending) {
        if (g_snap.rules_seq != g_rule_seq_seen) {
            g_rule_pending = 0;
            InvalidateRect(g_window, &g_layout.rules, FALSE);
        } else if (GetTickCount64() - g_rule_pending_ms > 3000) {
            g_rule_pending = 0;
            pf_log_write(PF_LOG_WARN, "规则操作超时，请检查会话状态");
            InvalidateRect(g_window, &g_layout.rules, FALSE);
        }
    }
    if (previous_seq != g_snap.rules_seq || previous_rows != g_snap.rule_total)
        InvalidateRect(g_window, &g_layout.rules, FALSE);
    if (g_tick % 10 == 0 && g_snap.rule_total > 0)
        InvalidateRect(g_window, &g_layout.rules, FALSE);
    if (g_rule_tab == 4 && socks_changed)
        InvalidateRect(g_window, &g_layout.rules, FALSE);

    if (g_tick % 10 == 0) {
        unsigned long long bytes = g_snap.to_remote + g_snap.to_local;
        ULONGLONG now = GetTickCount64();
        unsigned sample = 0;

        if (g_snap.state == PF_APP_ONLINE) {
            if (g_rate_last_ms != 0 && now > g_rate_last_ms) {
                double rate = (double)(bytes - g_rate_last_bytes) * 1000.0 /
                              (double)(now - g_rate_last_ms);

                if (rate > 0.0)
                    sample = rate > 4294967295.0 ? 4294967295u
                                                 : (unsigned)rate;
            }
        }
        g_rate_bps = sample;
        g_rate_last_bytes = bytes;
        g_rate_last_ms = g_snap.state == PF_APP_ONLINE ? now : 0;
        for (unsigned i = 0; i + 1 < PF_UI_SPARK_POINTS; i++)
            g_rate_spark[i] = g_rate_spark[i + 1];
        g_rate_spark[PF_UI_SPARK_POINTS - 1] = sample;
    }
    {
        SYSTEMTIME now;

        GetLocalTime(&now);
        if (now.wMinute != g_clock_minute) {
            g_clock_minute = now.wMinute;
            InvalidateRect(g_window, &g_layout.status, FALSE);
        }
    }

    {
        pf_tray_state state;

        state.online = app_online();
        state.busy = g_snap.state == PF_APP_CONNECTING ||
                     g_snap.state == PF_APP_RETRYING;
        state.rules_total = g_snap.rule_total;
        state.rules_enabled = g_snap.rule_enabled;
        state.window_visible = IsWindowVisible(g_window) && !IsIconic(g_window);
        pf_tray_set_state(&state);
    }
    if (!g_tray_autostart_synced) {
        g_tray_autostart_synced = 1;
        pf_tray_autostart_apply(g_snap.autostart);
    }
    if (g_snap.state == PF_APP_FATAL && !g_fatal_shown) {
        wchar_t text[512];

        g_fatal_shown = 1;
        ui_error_text(&g_snap, text, sizeof(text) / sizeof(text[0]));
        MessageBoxW(g_window, text, L"连接失败", MB_OK | MB_ICONERROR);
    } else if (g_snap.state != PF_APP_FATAL) {
        g_fatal_shown = 0;
    }

    g_tick++;
    if (g_tick % 5 == 0) {
        if (GetTickCount64() - g_caret_reset_ms >= 500)
            g_caret_on = !g_caret_on;
        if (g_focus != FIELD_NONE)
            InvalidateRect(g_window, &g_layout.rail_card1, FALSE);
        if (g_terminal_focus) {
            g_term_cursor_on = !g_term_cursor_on;
            InvalidateRect(g_window, &g_layout.rules_body, FALSE);
        }
        if (g_rule_tab == 4 && g_socks_focus != SOCKS_FIELD_NONE)
            InvalidateRect(g_window, &g_layout.rules, FALSE);
    }
    if (hero_changed || (g_tick % 10 == 1 && app_online()))
        InvalidateRect(g_window, &g_layout.hero, FALSE);
    if (previous != g_snap.state)
        ui_invalidate(&g_layout.rail_card1);
    if (details_changed)
        ui_invalidate(&g_layout.session_details);
}

/* 功能：按相同的字符换行规则测量或绘制会话值文本，返回内容底部的纵坐标。
   内容高度不依赖视口高度，避免较矮的侧栏丢失后续文本。 */
static int session_value_layout(HDC dc, wchar_t *text, RECT bounds, int paint)
{
    int offset = 0, length = (int)wcslen(text);
    int y = bounds.top, line_h = pf_ui_px(16);
    HGDIOBJ old = SelectObject(dc, pf_theme_cur.mono_small);
    while (offset < length && bounds.right > bounds.left) {
        SIZE size;
        int fit = 0;
        RECT line = {bounds.left, y, bounds.right, y + line_h};
        if (!GetTextExtentExPointW(dc, text + offset, length - offset,
                                   bounds.right - bounds.left, &fit, NULL, &size) || fit < 1)
            break;
        /* Never split a UTF-16 surrogate pair at a line boundary. */
        if (fit < length - offset && text[offset + fit - 1] >= 0xD800 &&
            text[offset + fit - 1] <= 0xDBFF) {
            if (fit == 1) fit++;
            else fit--;
        }
        if (paint) {
            wchar_t saved = text[offset + fit];
            text[offset + fit] = L'\0';
            pf_ui_text(dc, pf_theme_cur.mono_small, pf_theme_cur.text,
                       text + offset, line,
                       DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            text[offset + fit] = saved;
        }
        offset += fit;
        y += line_h;
    }
    SelectObject(dc, old);
    return y;
}

/* 功能：测量或绘制会话详情各行（认证方式、加密算法、密钥交换、保活间隔、主机密钥指纹），
   返回内容总高度。 */
static int session_details_layout(HDC dc, RECT body, int paint)
{
    const wchar_t *labels[] = {L"认证方式", L"加密算法", L"密钥交换", L"保活间隔"};
    const char *values[] = {g_snap.auth, g_snap.cipher, g_snap.kex, "15 s (default)"};
    int y = body.top, row_h = pf_ui_px(26);
    UINT flags = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;
    wchar_t text[160];
    RECT row, value;

    for (int i = 0; i < 4; ++i) {
        rect_set(&row, body.left, y, body.left + pf_ui_px(70), y + row_h);
        rect_set(&value, row.right, y + pf_ui_px(5), body.right, body.bottom);
        if (paint)
            pf_ui_text(dc, pf_theme_cur.body_sm, pf_theme_cur.muted, labels[i], row, flags);
        if (!values[i][0] || pf_utf8_to_wide(values[i], text, 160) != 0)
            wcscpy(text, L"—");
        int bottom = session_value_layout(dc, text, value, paint);
        y = max(row.bottom, bottom + pf_ui_px(5));
    }
    rect_set(&row, body.left, y, body.right, y + row_h);
    if (paint)
        pf_ui_text(dc, pf_theme_cur.body_sm, pf_theme_cur.muted, L"主机密钥指纹", row, flags);
    if (!g_snap.hostkey_fp[0] || pf_utf8_to_wide(g_snap.hostkey_fp, text, 160) != 0)
        wcscpy(text, L"—");
    rect_set(&value, body.left, row.bottom, body.right, body.bottom);
    return session_value_layout(dc, text, value, paint) - body.top;
}

/* 功能：绘制“会话详情”卡片，测量内容高度，内容超出可视区域时提供滚动条。 */
static void draw_session_details(HDC dc)
{
    RECT card = g_layout.session_details;
    RECT body, content;
    int online = g_snap.state == PF_APP_ONLINE;
    int saved, height, content_h, thumb_h, travel;

    g_session_scroll_max = 0;
    SetRectEmpty(&g_session_view);
    SetRectEmpty(&g_session_scroll_track);
    SetRectEmpty(&g_session_scroll_thumb);
    if (card.bottom - card.top < pf_ui_px(42)) return;
    if (!online)
        card.bottom = min(card.bottom, card.top + pf_ui_px(90));
    pf_ui_card(dc, card, 0);
    draw_card_header(dc, card, L"会话详情", L"只读", PF_BADGE_GHOST, 60);
    rect_set(&body, card.left + pf_ui_px(12), card.top + pf_ui_px(43),
             card.right - pf_ui_px(24), card.bottom - pf_ui_px(10));
    if (!online) {
        g_session_scroll = 0;
        g_session_focus = 0;
        body.right = card.right - pf_ui_px(12);
        pf_ui_text(dc, pf_theme_cur.body_sm, pf_theme_cur.muted,
                   L"SSH 连接建立后显示会话详情", body,
                   DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
        return;
    }
    height = body.bottom - body.top;
    if (height <= 0 || body.right <= body.left) return;
    g_session_view = body;
    content_h = session_details_layout(dc, body, 0);
    g_session_scroll_max = max(0, content_h - height);
    g_session_scroll = clamp_int(g_session_scroll, 0, g_session_scroll_max);
    saved = SaveDC(dc);
    if (saved == 0) return;
    IntersectClipRect(dc, body.left, body.top, body.right, body.bottom);
    content = body;
    OffsetRect(&content, 0, -g_session_scroll);
    session_details_layout(dc, content, 1);
    RestoreDC(dc, saved);
    if (g_session_scroll_max > 0) {
        rect_set(&g_session_scroll_track, card.right - pf_ui_px(16), body.top,
                 card.right - pf_ui_px(8), body.bottom);
        thumb_h = min(height, max(pf_ui_px(24),
                                  (int)((long long)height * height / content_h)));
        travel = height - thumb_h;
        g_session_scroll_thumb = g_session_scroll_track;
        g_session_scroll_thumb.top += (int)((long long)travel *
                                            g_session_scroll / g_session_scroll_max);
        g_session_scroll_thumb.bottom = g_session_scroll_thumb.top + thumb_h;
        pf_ui_round(dc, g_session_scroll_track, pf_ui_px(3),
                    pf_theme_cur.panel_2, PF_COLOR_NONE);
        pf_ui_round(dc, g_session_scroll_thumb, pf_ui_px(3),
                    g_session_scroll_drag ? pf_theme_cur.lime : pf_theme_cur.muted,
                    PF_COLOR_NONE);
    }
    if (g_session_focus && GetFocus() == g_window)
        pf_ui_round(dc, card, pf_theme_cur.radius_card, PF_COLOR_NONE, pf_theme_cur.lime);
}

/* 功能：计算侧栏主题选择器第 index 个选项的矩形；几何与 pf_ui_segment 内部一致，
   保证命中测试精确落在色块上。 */
static void rail_theme_cell_rect(const RECT *seg, int index, RECT *rc)
{
    int inset = pf_ui_px(3);
    int gap = pf_ui_px(2);
    int width = ((seg->right - seg->left) - 2 * inset - 2 * gap) / 3;

    rc->left = seg->left + inset + index * (width + gap);
    rc->right = index == 2 ? seg->right - inset : rc->left + width;
    rc->top = seg->top + inset;
    rc->bottom = seg->bottom - inset;
}

/* 功能：绘制左侧“连接配置”页：服务器地址/端口、认证方式、私钥或密码、连接按钮及主题选择器。 */
static void draw_connection_page(HDC dc)
{
    RECT card = g_layout.rail_card1;
    RECT rc;
    RECT input;
    RECT seg;
    RECT button;
    int x = card.left + pf_ui_px(12);
    int right = card.right - pf_ui_px(12);
    int y;
    int port_w = pf_ui_px(80);
    int enabled;
    static const wchar_t *const auth_labels[2] = {L"私钥", L"密码"};

    ui_ensure_loaded();

    pf_ui_card(dc, card, 0);
    draw_card_header(dc, card, L"连接配置", state_badge_text(g_snap.state),
                     state_badge_kind(g_snap.state), 90);

    y = card.top + pf_ui_px(44);
    draw_field_label(dc, x, y, right - port_w - pf_ui_px(8), L"服务器地址",
                     NULL, pf_theme_cur.faint);
    draw_field_label(dc, right - port_w, y, right, L"端口", NULL,
                     pf_theme_cur.faint);
    rect_set(&input, x, y + pf_ui_px(18), right - port_w - pf_ui_px(8),
             y + pf_ui_px(50));
    hit_add(HIT_HOST, input);
    draw_field(dc, input, FIELD_HOST, L"例如 192.168.1.10");
    {
        RECT arrow = host_dropdown_rect(input);

        hit_add(HIT_HOST_DROPDOWN, arrow);
        draw_host_dropdown(dc, input, g_hover == HIT_HOST_DROPDOWN);
    }
    rect_set(&input, right - port_w, y + pf_ui_px(18), right, y + pf_ui_px(50));
    hit_add(HIT_PORT, input);
    draw_field(dc, input, FIELD_PORT, L"22");

    y = card.top + pf_ui_px(102);
    draw_field_label(dc, x, y, right, L"认证方式",
                     g_snap.password_lost ? L"旧密码无法解密，请重输"
                                          : L"TOFU 主机密钥",
                     g_snap.password_lost ? pf_theme_cur.amber
                                          : pf_theme_cur.faint);
    rect_set(&seg, x, y + pf_ui_px(18), right, y + pf_ui_px(52));
    pf_ui_segment(dc, seg, auth_labels, 2, g_auth == PF_AUTH_PASSWORD ? 1 : 0,
                  g_hover == HIT_AUTH_KEY ? 0
                                          : (g_hover == HIT_AUTH_PASS ? 1 : -1));
    {
        RECT cell = seg;
        int mid = (seg.left + seg.right) / 2;

        cell.right = mid;
        hit_add(HIT_AUTH_KEY, cell);
        cell.left = mid;
        cell.right = seg.right;
        hit_add(HIT_AUTH_PASS, cell);
    }

    y = card.top + pf_ui_px(162);
    if (g_auth == PF_AUTH_KEY) {
        draw_field_label(dc, x, y, right, L"私钥文件", L"ed25519",
                         pf_theme_cur.faint);
        rect_set(&input, x, y + pf_ui_px(18),
                 right - pf_ui_px(52) - pf_ui_px(8), y + pf_ui_px(50));
        hit_add(HIT_KEY, input);
        draw_field(dc, input, FIELD_KEY, L"选择私钥文件");
        rect_set(&input, right - pf_ui_px(52), y + pf_ui_px(18), right,
                 y + pf_ui_px(50));
        hit_add(HIT_BROWSE, input);
        pf_ui_button(dc, input, L"浏览", PF_BUTTON_SECONDARY,
                     control_part(HIT_BROWSE));
    } else {
        draw_field_label(dc, x, y, right, L"登录密码", L"仅本地保存",
                         pf_theme_cur.faint);
        rect_set(&input, x, y + pf_ui_px(18),
                 right - pf_ui_px(34) - pf_ui_px(8), y + pf_ui_px(50));
        hit_add(HIT_PASS, input);
        draw_field(dc, input, FIELD_PASSWORD, L"输入登录密码");
        rect_set(&input, right - pf_ui_px(34), y + pf_ui_px(18), right,
                 y + pf_ui_px(50));
        hit_add(HIT_EYE, input);
        draw_eye_button(dc, input, g_pass_visible, g_hover == HIT_EYE);
    }

    enabled = !(g_snap.state == PF_APP_CONNECTING ||
                g_snap.state == PF_APP_STOPPING);
    rect_set(&button, x, card.top + pf_ui_px(220), right,
             card.top + pf_ui_px(256));
    if (enabled)
        hit_add(HIT_CONNECT, button);
    {
        const wchar_t *label = L"建立 SSH 会话";
        pf_button_kind kind = PF_BUTTON_PRIMARY;

        if (g_snap.state == PF_APP_CONNECTING)
            label = L"正在连接…";
        else if (g_snap.state == PF_APP_STOPPING)
            label = L"正在断开…";
        else if (state_connected(g_snap.state) ||
                 g_snap.state == PF_APP_FATAL) {
            label = L"断开连接";
            kind = PF_BUTTON_DANGER;
        }
        pf_ui_button(dc, button, label, kind,
                     enabled ? control_part(HIT_CONNECT) : PF_PART_DISABLED);
    }

    /* Settings is a navigation item, not part of the connection form. */
    rc = g_layout.rail_foot;
    pf_ui_text(dc, pf_theme_cur.body_sm,
               g_snap.legacy_migrated ? pf_theme_cur.amber
                                      : pf_theme_cur.faint,
               g_snap.legacy_migrated
                   ? L"已迁移旧版 cfg.ini · 密码已加密"
                   : L"配置自动保存 · cfg.ini",
               rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                       DT_NOPREFIX);

    /* Theme picker pinned to the bottom-left corner of the rail. */
    {
        const wchar_t *labels[3];
        RECT block = g_layout.rail_theme;
        RECT caption;
        RECT seg;
        RECT cell;
        int hot = -1;

        for (int i = 0; i < 3; i++)
            labels[i] = pf_theme_label((pf_theme_kind)i);
        rect_set(&caption, block.left, block.top, block.right,
                 block.top + pf_ui_px(16));
        pf_ui_text(dc, pf_theme_cur.body_sm, pf_theme_cur.muted, L"主题",
                   caption,
                   DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        rect_set(&seg, block.left, block.top + pf_ui_px(20), block.right,
                 block.bottom - pf_ui_px(4));
        if (g_hover == HIT_SET_THEME0)
            hot = 0;
        else if (g_hover == HIT_SET_THEME1)
            hot = 1;
        else if (g_hover == HIT_SET_THEME2)
            hot = 2;
        pf_ui_segment(dc, seg, labels, 3, (unsigned)pf_theme_kind_cur(), hot);
        for (int i = 0; i < 3; i++) {
            rail_theme_cell_rect(&seg, i, &cell);
            hit_add((pf_hit_id)((int)HIT_SET_THEME0 + i), cell);
        }
    }
}

/* 功能：绘制顶部工作区页签（转发规则、终端、文件传输、运行日志、SOCKS5 服务、设置），
   并登记各页签的命中区域。 */
static void draw_workspace_tabs(HDC dc)
{
    static const wchar_t *const labels[] = {
        L"转发规则", L"终端", L"文件传输", L"运行日志", L"SOCKS5 服务", L"设置"
    };
    static const pf_hit_id ids[] = { HIT_PAGE_FORWARD, HIT_RULE_TAB_TERM,
        HIT_PAGE_SFTP, HIT_PAGE_LOGS, HIT_PAGE_SOCKS_SERVER, HIT_PAGE_SETTINGS };
    const int pages[] = { 0, 2, 3, 5, 4, 6 };
    RECT bar = g_layout.page_tabs;
    int inset = pf_ui_px(10);
    int width = min(pf_ui_px(104), (bar.right - bar.left - 2 * inset) / 6);
    pf_ui_line(dc, bar.left, bar.bottom - 1, bar.right, bar.bottom - 1, pf_theme_cur.line);
    for (int i = 0; i < 6; ++i) {
        int active = (g_rule_tab == 1 ? 0 : g_rule_tab) == pages[i];
        RECT tab = {bar.left + inset + i * width, bar.top,
                    bar.left + inset + (i + 1) * width, bar.bottom};
        hit_add(ids[i], tab);
        pf_ui_text(dc, active ? pf_theme_cur.body_semi : pf_theme_cur.body,
                   active || g_hover == ids[i] ? pf_theme_cur.text : pf_theme_cur.muted,
                   labels[i], tab, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        if (active) {
            RECT mark = {tab.left + inset, tab.bottom - pf_ui_px(3), tab.right - inset, tab.bottom};
            pf_ui_fill(dc, &mark, pf_theme_cur.lime);
        }
    }
}

/* 功能：把字节速率格式化为 B/s、KB/s 或 MB/s 文本。 */
static void ui_rate_text(unsigned bps, wchar_t *out, size_t cch)
{
    if (bps >= 1000000u)
        _snwprintf(out, cch, L"%.1f MB/s", (double)bps / 1000000.0);
    else if (bps >= 1000u)
        _snwprintf(out, cch, L"%.1f KB/s", (double)bps / 1000.0);
    else
        _snwprintf(out, cch, L"%u B/s", bps);
    out[cch - 1] = L'\0';
}

/* 功能：按从旧到新的顺序绘制最近 40 个一秒速率采样，以采样窗口峰值缩放；
   全为零时不绘制，避免看起来像一条多余的下划线。 */
static void draw_sparkline(HDC dc, RECT rc)
{
    unsigned peak = 0;
    int x0 = rc.left;
    int y0 = rc.bottom - pf_ui_px(2);
    int step;
    HPEN pen;
    HGDIOBJ old;

    for (unsigned i = 0; i < PF_UI_SPARK_POINTS; i++) {
        if (g_rate_spark[i] > peak)
            peak = g_rate_spark[i];
    }
    if (peak == 0)
        return;
    step = (rc.right - rc.left) / (PF_UI_SPARK_POINTS - 1);
    if (step < 1)
        step = 1;
    pen = CreatePen(PS_SOLID, 1, pf_theme_cur.faint);
    if (pen == NULL)
        return;
    old = SelectObject(dc, pen);
    for (unsigned i = 0; i < PF_UI_SPARK_POINTS; i++) {
        int y = y0 - (int)((unsigned long long)g_rate_spark[i] *
                           (unsigned)(y0 - rc.top) / peak);

        if (i == 0)
            MoveToEx(dc, x0, y, NULL);
        else
            LineTo(dc, x0 + (int)i * step, y);
    }
    SelectObject(dc, old);
    DeleteObject(pen);
}

/* 功能：绘制统计列中的标签和数值（small_value 控制数值字号）。 */
static void draw_stat(HDC dc, RECT column, const wchar_t *label,
                      const wchar_t *value, int small_value)
{
    RECT label_rc;
    RECT value_rc;

    rect_set(&label_rc, column.left + pf_ui_px(14), column.top + pf_ui_px(6),
             column.right - pf_ui_px(6), column.top + pf_ui_px(27));
    /* Chinese labels use the UI face: the mono face has no CJK glyphs and
       falls back to a mismatched system font. */
    pf_ui_text(dc, pf_theme_cur.body_sm, pf_theme_cur.muted, label, label_rc,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    rect_set(&value_rc, column.left + pf_ui_px(14), column.top + pf_ui_px(28),
             column.right - pf_ui_px(6), column.top + pf_ui_px(52));
    pf_ui_text(dc, small_value ? pf_theme_cur.stat_sm : pf_theme_cur.stat,
               pf_theme_cur.text, value, value_rc,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

/* 功能：绘制顶部状态卡片：状态圆点、连接标题与地址、会话统计以及“全部启动/全部停止”按钮。 */
static void draw_hero(HDC dc)
{
    RECT ring;
    RECT text;
    RECT column;
    int cx;
    int cy;
    int col_w;
    int radius = pf_ui_px(20);
    const wchar_t *title = L"隧道离线";
    wchar_t sub[512];
    wchar_t endpoint[320];
    wchar_t running[32];
    wchar_t active[32];
    wchar_t duration[32];
    wchar_t rate[32];
    RECT spark;
    COLORREF dot = pf_theme_cur.dot_off;

    pf_ui_card(dc, g_layout.hero, 1);

    pf_ui_format_endpoint(g_host, g_port, endpoint, 320);
    switch (g_snap.state) {
    case PF_APP_CONNECTING:
        title = L"正在连接";
        dot = pf_theme_cur.amber;
        _snwprintf(sub, 512, L"%ls · 正在握手与认证…", endpoint);
        break;
    case PF_APP_ONLINE:
        title = L"隧道在线";
        dot = pf_theme_cur.green;
        _snwprintf(sub, 512, L"%ls · 会话已认证", endpoint);
        break;
    case PF_APP_RETRYING:
        title = L"连接重试中";
        dot = pf_theme_cur.amber;
        _snwprintf(sub, 512, L"%ls · 连接中断，正在自动重连…", endpoint);
        break;
    case PF_APP_FATAL:
        title = L"连接失败";
        dot = pf_theme_cur.red;
        ui_error_text(&g_snap, sub, 512);
        break;
    case PF_APP_STOPPING:
        title = L"正在断开";
        dot = pf_theme_cur.amber;
        _snwprintf(sub, 512, L"%ls · 正在关闭 SSH 会话…", endpoint);
        break;
    default:
        _snwprintf(sub, 512, L"%ls · 等待建立会话", endpoint);
        break;
    }
    sub[511] = L'\0';

    cx = g_layout.hero_id.left + radius;
    cy = (g_layout.hero_id.top + g_layout.hero_id.bottom) / 2;
    rect_set(&ring, cx - radius, cy - radius, cx + radius, cy + radius);
    pf_ui_round(dc, ring, radius, pf_theme_cur.bg_input, pf_theme_cur.line_2);
    rect_set(&ring, cx - pf_ui_px(7), cy - pf_ui_px(7), cx + pf_ui_px(7),
             cy + pf_ui_px(7));
    pf_ui_round(dc, ring, pf_ui_px(7), dot, PF_COLOR_NONE);

    rect_set(&text, g_layout.hero_id.left + pf_ui_px(52),
             g_layout.hero_id.top + pf_ui_px(2), g_layout.hero_id.right,
             g_layout.hero_id.top + pf_ui_px(18));
    pf_ui_text(dc, pf_theme_cur.mono_small, pf_theme_cur.faint, L"SSH SESSION",
               text, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    rect_set(&text, g_layout.hero_id.left + pf_ui_px(52),
             g_layout.hero_id.top + pf_ui_px(20), g_layout.hero_id.right,
             g_layout.hero_id.top + pf_ui_px(50));
    pf_ui_text(dc, pf_theme_cur.display, pf_theme_cur.text, title, text,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
               DT_NOPREFIX);
    rect_set(&text, g_layout.hero_id.left + pf_ui_px(52),
             g_layout.hero_id.top + pf_ui_px(50), g_layout.hero_id.right,
             g_layout.hero_id.top + pf_ui_px(67));
    pf_ui_text(dc, pf_theme_cur.mono,
               g_snap.state == PF_APP_FATAL ? pf_theme_cur.red
                                            : pf_theme_cur.muted,
               endpoint, text,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
               DT_NOPREFIX);
    rect_set(&text, g_layout.hero_id.left + pf_ui_px(52),
             g_layout.hero_id.top + pf_ui_px(68), g_layout.hero_id.right,
             g_layout.hero_id.top + pf_ui_px(84));
    pf_ui_text(dc, pf_theme_cur.body_sm,
               g_snap.state == PF_APP_FATAL ? pf_theme_cur.red
                                            : pf_theme_cur.muted,
               g_snap.state == PF_APP_ONLINE ? L"会话已认证"
                   : g_snap.state == PF_APP_CONNECTING ? L"正在握手与认证"
                   : g_snap.state == PF_APP_RETRYING ? L"连接中断，正在自动重连"
                   : g_snap.state == PF_APP_STOPPING ? L"正在关闭 SSH 会话"
                   : g_snap.state == PF_APP_FATAL ? sub : L"等待建立会话",
               text, DT_LEFT | DT_VCENTER | DT_SINGLELINE |
                     DT_END_ELLIPSIS | DT_NOPREFIX);

    col_w = (g_layout.hero_stats.right - g_layout.hero_stats.left) / 4;
    if (g_layout.hero_stacked)
        pf_ui_line(dc, g_layout.hero_stats.left, g_layout.hero_stats.top,
                   g_layout.hero_stats.right, g_layout.hero_stats.top,
                   pf_theme_cur.line);
    else
        pf_ui_line(dc, g_layout.hero_stats.left, g_layout.hero_stats.top,
                   g_layout.hero_stats.left, g_layout.hero_stats.bottom,
                   pf_theme_cur.line);

    _snwprintf(running, 32, L"%d / %d", g_snap.rule_bound, g_snap.rule_total);
    running[31] = L'\0';
    _snwprintf(active, 32, L"%u", g_snap.active);
    active[31] = L'\0';
    ui_rate_text(g_rate_bps, rate, 32);
    ui_duration_text(g_snap.state == PF_APP_ONLINE ? g_snap.connected_ms : 0,
                     duration, 32);

    for (unsigned i = 0; i < 4; i++) {
        rect_set(&column, g_layout.hero_stats.left + (int)i * col_w,
                 g_layout.hero_stats.top, g_layout.hero_stats.left +
                 (int)(i + 1) * col_w, g_layout.hero_stats.bottom);
        if (i > 0)
            pf_ui_line(dc, column.left, column.top, column.left,
                       column.bottom, pf_theme_cur.line);
        if (i == 0)
            draw_stat(dc, column, L"运行规则", running, 0);
        else if (i == 1)
            draw_stat(dc, column, L"活跃连接", active, 0);
        else if (i == 2) {
            draw_stat(dc, column, L"当前吞吐", rate, 0);
            rect_set(&spark, column.left + pf_ui_px(14),
                     column.top + pf_ui_px(52), column.right - pf_ui_px(8),
                     column.bottom - pf_ui_px(4));
            if (spark.bottom > spark.top + pf_ui_px(6))
                draw_sparkline(dc, spark);
        } else
            draw_stat(dc, column, L"会话时长", duration, 1);
    }

    {
        int can_start = app_online() && g_snap.rule_total > 0 &&
                        !g_rule_pending;
        int can_stop = can_start && g_snap.rule_enabled > 0;

        if (can_start)
            hit_add(HIT_HERO_START, g_layout.hero_start);
        if (can_stop)
            hit_add(HIT_HERO_STOP, g_layout.hero_stop);
        pf_ui_button(dc, g_layout.hero_start, L"全部启动", PF_BUTTON_PRIMARY,
                     can_start ? control_part(HIT_HERO_START)
                               : PF_PART_DISABLED);
        pf_ui_button(dc, g_layout.hero_stop, L"全部停止", PF_BUTTON_SECONDARY,
                     can_stop ? control_part(HIT_HERO_STOP)
                              : PF_PART_DISABLED);
    }
}

/* 功能：根据按下/悬停的行索引返回规则行内控件（开关、删除按钮）的绘制状态。 */
static pf_part_state rule_part(pf_hit_id id, int index)
{
    if (g_pressed == id && g_click_index == index)
        return PF_PART_PRESSED;
    if (g_hover == id && g_hover_index == index)
        return PF_PART_HOVER;
    return PF_PART_NORMAL;
}

/* 功能：绘制规则表中的端口号及其下方的小字说明（dim 为真时使用弱化颜色）。 */
static void draw_rule_port(HDC dc, RECT cell, unsigned port, const wchar_t *sub,
                           int dim)
{
    RECT port_rc = cell;
    RECT sub_rc = cell;
    wchar_t text[32];

    port_rc.top += pf_ui_px(6);
    port_rc.bottom = port_rc.top + pf_ui_px(18);
    port_rc.left += pf_ui_px(4);
    port_rc.right -= pf_ui_px(4);
    _snwprintf(text, 32, L"%u", port);
    text[31] = L'\0';
    pf_ui_text(dc, pf_theme_cur.mono_semi,
               dim ? pf_theme_cur.faint : pf_theme_cur.text, text, port_rc,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    sub_rc.top = port_rc.bottom - pf_ui_px(1);
    sub_rc.bottom = cell.bottom - pf_ui_px(4);
    sub_rc.left += pf_ui_px(4);
    sub_rc.right -= pf_ui_px(4);
    pf_ui_text(dc, pf_theme_cur.mono_small, pf_theme_cur.faint, sub, sub_rc,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                   DT_NOPREFIX);
}

/* Rules assign semantic roles; schemes choose their display colours. */
typedef struct {
    COLORREF background, foreground;
    COLORREF ansi[16];
} terminal_scheme;

static const terminal_scheme g_term_schemes[2] = {
    { RGB(30,33,40), RGB(216,222,233), {
        RGB(40,44,52), RGB(224,108,117), RGB(152,195,121), RGB(229,192,123),
        RGB(97,175,239), RGB(198,120,221), RGB(86,182,194), RGB(171,178,191),
        RGB(92,99,112), RGB(255,128,139), RGB(181,225,144), RGB(255,216,145),
        RGB(132,202,255), RGB(224,154,245), RGB(120,214,225), RGB(255,255,255)
    } },
    { RGB(15,27,43), RGB(220,230,240), {
        RGB(32,48,66), RGB(247,118,142), RGB(158,206,106), RGB(224,175,104),
        RGB(122,162,247), RGB(187,154,247), RGB(125,207,255), RGB(192,202,245),
        RGB(86,104,130), RGB(255,150,169), RGB(190,234,145), RGB(255,210,140),
        RGB(155,193,255), RGB(215,184,255), RGB(165,230,255), RGB(255,255,255)
    } }
};
#define PF_TERM_BG (g_term_schemes[g_term_scheme].background)
#define PF_TERM_FG (g_term_schemes[g_term_scheme].foreground)

/* 功能：按高亮语义角色返回当前终端配色方案中对应的颜色。 */
static COLORREF term_highlight_color(pf_highlight_role role)
{
    static const unsigned indices[PF_HL_COUNT] = {7, 4, 2, 6, 1, 3, 2};
    return g_term_schemes[g_term_scheme].ansi[indices[role]];
}

/* 功能：把 libvterm 颜色（默认色、索引色或 RGB）转换为当前配色方案下的 COLORREF。 */
static COLORREF term_color(VTermColor color, int foreground)
{
    if (color.type & VTERM_COLOR_DEFAULT_MASK)
        return foreground ? PF_TERM_FG : PF_TERM_BG;
    if (VTERM_COLOR_IS_INDEXED(&color)) {
        unsigned i = color.indexed.idx;
        if (i < 16) return g_term_schemes[g_term_scheme].ansi[i];
        if (i < 232) {
            unsigned n = i - 16, r = n / 36, g = (n / 6) % 6, b = n % 6;
            return RGB(r ? 55 + r * 40 : 0, g ? 55 + g * 40 : 0,
                       b ? 55 + b * 40 : 0);
        }
        if (i < 256) {
            BYTE c = (BYTE)(8 + (i - 232) * 10);
            return RGB(c, c, c);
        }
    }
    return RGB(color.rgb.red, color.rgb.green, color.rgb.blue);
}

/* 功能：按当前 DPI 延迟创建终端字体，失败时返回主题的备用等宽字体。 */
static HFONT terminal_font_get(void)
{
    if (g_term_font == NULL) {
        g_term_font = CreateFontW(-MulDiv(g_term_font_px, (int)pf_theme_dpi(), 96),
                                  0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_TT_PRECIS,
                                  CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                  FIXED_PITCH | FF_MODERN, g_term_font_name);
    }
    return g_term_font != NULL ? g_term_font : pf_theme_cur.mono_small;
}

/* 功能：打开等宽字体选择对话框，应用并保存终端字体设置，重新计算终端尺寸。 */
static void terminal_choose_font(void)
{
    CHOOSEFONTW choose;
    LOGFONTW font;
    HFONT selected;
    HDC dc;
    TEXTMETRIC metrics;
    int logical_px;

    memset(&font, 0, sizeof(font));
    font.lfHeight = -MulDiv(g_term_font_px, (int)pf_theme_dpi(), 96);
    font.lfPitchAndFamily = FIXED_PITCH | FF_MODERN;
    wcsncpy(font.lfFaceName, g_term_font_name, LF_FACESIZE - 1);
    memset(&choose, 0, sizeof(choose));
    choose.lStructSize = sizeof(choose);
    choose.hwndOwner = g_window;
    choose.lpLogFont = &font;
    choose.Flags = CF_SCREENFONTS | CF_FIXEDPITCHONLY | CF_INITTOLOGFONTSTRUCT;
    choose.nFontType = FIXED_PITCH;
    if (!ChooseFontW(&choose))
        return;

    logical_px = MulDiv(abs(font.lfHeight), 96, (int)pf_theme_dpi());
    if (logical_px < 12) logical_px = 12;
    if (logical_px > 48) logical_px = 48;
    selected = CreateFontW(-MulDiv(logical_px, (int)pf_theme_dpi(), 96),
                           0, 0, 0, font.lfWeight, font.lfItalic,
                           font.lfUnderline, font.lfStrikeOut,
                           font.lfCharSet, OUT_TT_PRECIS,
                           CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           FIXED_PITCH | FF_MODERN, font.lfFaceName);
    if (selected == NULL)
        return;

    if (g_term_font != NULL)
        DeleteObject(g_term_font);
    g_term_font = selected;
    wcsncpy(g_term_font_name, font.lfFaceName, LF_FACESIZE - 1);
    g_term_font_name[LF_FACESIZE - 1] = L'\0';
    g_term_font_px = logical_px;
    terminal_schedule_resize();
    dc = GetDC(g_window);
    if (dc != NULL) {
        SelectObject(dc, g_term_font);
        if (GetTextMetricsW(dc, &metrics))
            g_term_resize_pending = 1;
        ReleaseDC(g_window, dc);
    }
    ui_save_settings();
    InvalidateRect(g_window, &g_layout.rules_body, FALSE);
}

/* 功能：按可用区域及字体度量调整本地终端行列数，并延迟发送远端 PTY 尺寸更新。 */
static void terminal_schedule_resize(void)
{
    RECT out = g_layout.rules_body;
    HDC dc;
    HFONT old;
    TEXTMETRIC tm;
    int cell_w = pf_ui_px(8);
    int cell_h = pf_ui_px(18);
    unsigned cols, rows;
    out.left += pf_ui_px(13); out.right -= pf_ui_px(29);
    out.top += pf_ui_px(6); out.bottom -= pf_ui_px(14);
    dc = GetDC(g_window);
    if (dc != NULL) {
        old = SelectObject(dc, terminal_font_get());
        if (GetTextMetricsW(dc, &tm)) {
            cell_w = tm.tmAveCharWidth > 0 ? tm.tmAveCharWidth : cell_w;
            cell_h = tm.tmHeight + tm.tmExternalLeading;
            if (cell_h < 1) cell_h = pf_ui_px(18);
        }
        SelectObject(dc, old);
        ReleaseDC(g_window, dc);
    }
    cols = (unsigned)((out.right - out.left) / cell_w);
    rows = (unsigned)((out.bottom - out.top) / cell_h);
    if (cols < 10) cols = 10;
    if (rows < 3) rows = 3;
    if (cols > 300) cols = 300;
    if (rows > 120) rows = 120;
    if (cols == g_term_cols && rows == g_term_rows)
        return;
    ui_terminal_clear_selection();
    g_term_cols = cols;
    g_term_rows = rows;
    if (g_terminal != NULL)
        pf_terminal_resize(g_terminal, (int)rows, (int)cols);
    g_term_resize_pending = 1;
    g_term_resize_at = GetTickCount64() + 150;
}

/* 功能：绘制远程终端区域：单元格文本与颜色、选区、滚动条和光标，并记录命中区域与字符尺寸。 */
static void draw_terminal(HDC dc)
{
    RECT out = g_layout.rules_body;
    int cell_w = pf_ui_px(8), cell_h = pf_ui_px(18);
    TEXTMETRIC tm;
    HFONT old_font;
    pf_terminal_info info;
    int max_scroll;
    pf_ui_fill(dc, &g_layout.rules_body, PF_TERM_BG);
    out.left += pf_ui_px(13); out.right -= pf_ui_px(29);
    out.top += pf_ui_px(6); out.bottom -= pf_ui_px(6) + pf_ui_px(8);
    hit_add(HIT_TERM_CMD, out);
    /* Reserve a separate rail so scrolling never steals a text-selection hit. */
    g_term_scroll_track = (RECT){out.right + pf_ui_px(8), out.top,
                                out.right + pf_ui_px(20), out.bottom};
    g_term_scroll_thumb = g_term_scroll_track;
    pf_ui_round(dc, g_term_scroll_track, pf_ui_px(5), pf_theme_cur.panel_2, PF_COLOR_NONE);
    if (g_terminal != NULL) {
        pf_terminal_info scroll_info;
        int history = pf_terminal_scrollback_count(g_terminal);
        if (pf_terminal_get_info(g_terminal, &scroll_info) == 0 &&
            !scroll_info.alternate_screen && history > 0) {
            int height = g_term_scroll_track.bottom - g_term_scroll_track.top;
            int thumb = (int)((long long)height * scroll_info.rows / (history + scroll_info.rows));
            int offset = g_term_scroll;
            if (thumb < pf_ui_px(28)) thumb = pf_ui_px(28);
            if (thumb > height) thumb = height;
            if (offset < 0) offset = 0;
            if (offset > history) offset = history;
            g_term_scroll_thumb.top += (int)((long long)(height - thumb) * (history - offset) / history);
            g_term_scroll_thumb.bottom = g_term_scroll_thumb.top + thumb;
            pf_ui_round(dc, g_term_scroll_thumb, pf_ui_px(5),
                        g_term_scroll_drag ? pf_theme_cur.lime : pf_theme_cur.muted,
                        PF_COLOR_NONE);
        }
    }
    /* Keep hit testing complete, but avoid decoding history for unrelated paints. */
    if (!RectVisible(dc, &out))
        return;
    old_font = SelectObject(dc, terminal_font_get());
    if (GetTextMetricsW(dc, &tm)) {
        if (tm.tmAveCharWidth > 0) cell_w = tm.tmAveCharWidth;
        cell_h = tm.tmHeight + tm.tmExternalLeading;
        if (cell_h < 1) cell_h = pf_ui_px(18);
    }
    g_term_view_rect = out;
    g_term_cell_w = cell_w;
    g_term_cell_h = cell_h;
    g_term_visible = (out.bottom - out.top) / cell_h;
    if (g_term_visible < 1) g_term_visible = 1;
    if (g_terminal == NULL) {
        RECT title = out;
        RECT hint = out;
        int middle = (out.top + out.bottom) / 2;
        title.top = middle - pf_ui_px(22);
        title.bottom = middle;
        hint.top = middle + pf_ui_px(2);
        hint.bottom = hint.top + pf_ui_px(20);
        pf_ui_text(dc, pf_theme_cur.body, PF_TERM_FG, L"远程终端", title,
                   DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        pf_ui_text(dc, pf_theme_cur.mono_small, RGB(152, 165, 184),
                   g_snap.terminal_ready
                       ? L"点击此区域并直接输入；Ctrl+C 中断"
                       : L"点击“连接终端”，使用主界面当前设置建立独立 SSH", hint,
                   DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                       DT_NOPREFIX);
        SelectObject(dc, old_font);
        return;
    }
    pf_terminal_get_info(g_terminal, &info);
    max_scroll = pf_terminal_scrollback_count(g_terminal);
    if (info.alternate_screen)
        g_term_scroll = 0;
    if (g_term_scroll > max_scroll) g_term_scroll = max_scroll;
    pf_terminal_set_scrollback_offset(g_terminal, g_term_scroll);
    SetBkMode(dc, OPAQUE);
    {
        int total_rows = max_scroll + info.rows;
        int view_start = total_rows - g_term_visible - g_term_scroll;
        if (view_start < 0) view_start = 0;
        for (int row = 0; row < g_term_visible; row++) {
            int source_row = view_start + row;
            int screen_row = source_row - max_scroll;
            int y = out.top + row * cell_h;
            VTermScreenCell line[300];
            pf_highlight_role roles[300] = {PF_HL_NONE};
            int cols = info.cols < 300 ? info.cols : 300;
            int have_line = source_row >= 0 && source_row < total_rows;
            if (y >= out.bottom) break;
            memset(line, 0, sizeof(line));
            for (int col = 0; col < cols && have_line; col++) {
                if (source_row < max_scroll)
                    pf_terminal_get_scrollback_cell(g_terminal, source_row,
                                                     col, &line[col]);
                else if (screen_row >= 0 && screen_row < info.rows)
                    pf_terminal_get_cell(g_terminal, screen_row, col, &line[col]);
            }
            if (g_term_highlight && !info.alternate_screen && have_line)
                pf_highlight_line(line, cols, roles);
            for (int col = 0; col < cols; col++) {
                VTermScreenCell cell = line[col];
                wchar_t chars[12];
                int n = 0, x = out.left + col * cell_w;
                COLORREF fg = PF_TERM_FG, bg = PF_TERM_BG;
                RECT cell_rc = {x, y, x + cell_w, y + cell_h};
                if (x >= out.right) break;
                /* A wide glyph keeps its codepoint in the lead cell and UINT32_MAX
                   in the trailing cell. The lead paints both columns, so the
                   trailing cell must not overpaint half of it with a space. */
                if (have_line && col > 0 && cell.chars[0] == UINT32_MAX)
                    continue;
                if (have_line) {
                    fg = term_color(cell.fg, 1); bg = term_color(cell.bg, 0);
                    /* Explicit remote colours/backgrounds and reverse video win. */
                    if (roles[col] != PF_HL_NONE &&
                        (cell.fg.type & VTERM_COLOR_DEFAULT_FG) &&
                        (cell.bg.type & VTERM_COLOR_DEFAULT_BG) &&
                        !cell.attrs.reverse && !cell.attrs.conceal)
                        fg = term_highlight_color(roles[col]);
                    if (cell.attrs.reverse) { COLORREF t = fg; fg = bg; bg = t; }
                    if (cell.attrs.conceal) fg = bg;
                    int selected = ui_terminal_cell_selected(source_row, col);
                    if (cell.width == 2) {
                        selected |= ui_terminal_cell_selected(source_row, col + 1);
                        /* Rasterise the full double-width glyph instead of
                           clipping it to one monospace cell. */
                        cell_rc.right = x + 2 * cell_w;
                        if (cell_rc.right > out.right)
                            cell_rc.right = out.right;
                    }
                    if ((cell.width == 0 || cell.chars[0] == UINT32_MAX) && col > 0)
                        selected |= ui_terminal_cell_selected(source_row, col - 1);
                    if (selected) { bg = RGB(58, 83, 116); fg = RGB(255, 255, 255); }
                    for (int k = 0; k < VTERM_MAX_CHARS_PER_CELL && cell.chars[k] &&
                                    cell.chars[k] != UINT32_MAX; k++) {
                        uint32_t cp = cell.chars[k];
                        if (cp <= 0xFFFF) chars[n++] = (wchar_t)cp;
                        else {
                            cp -= 0x10000;
                            chars[n++] = (wchar_t)(0xD800 + (cp >> 10));
                            chars[n++] = (wchar_t)(0xDC00 + (cp & 0x3FF));
                        }
                    }
                } else {
                    memset(&cell, 0, sizeof(cell));
                }
                SetBkColor(dc, bg); SetTextColor(dc, fg);
                ExtTextOutW(dc, x, y, ETO_OPAQUE | ETO_CLIPPED, &cell_rc,
                            n ? chars : L" ", n ? n : 1, NULL);
                if (cell.attrs.underline)
                    pf_ui_line(dc, x, y + cell_h - 2,
                               cell_rc.right, y + cell_h - 2, fg);
            }
        }
    }
    if (g_term_scroll == 0 && g_terminal_focus && g_term_cursor_on &&
        info.cursor_visible &&
        info.cursor.row >= 0 && info.cursor.row < info.rows &&
        info.cursor.col >= 0 && info.cursor.col < info.cols) {
        int x = out.left + info.cursor.col * cell_w;
        int y = out.top + info.cursor.row * cell_h;
        HPEN pen = CreatePen(PS_SOLID, pf_ui_px(2), RGB(255,255,255));
        HGDIOBJ prev = SelectObject(dc, pen);
        if (info.cursor_shape == VTERM_PROP_CURSORSHAPE_UNDERLINE) {
            MoveToEx(dc, x, y + cell_h - 1, NULL); LineTo(dc, x + cell_w, y + cell_h - 1);
        } else if (info.cursor_shape == VTERM_PROP_CURSORSHAPE_BAR_LEFT) {
            MoveToEx(dc, x, y, NULL); LineTo(dc, x, y + cell_h);
        } else {
            MoveToEx(dc, x, y, NULL); LineTo(dc, x, y + cell_h);
        }
        SelectObject(dc, prev); DeleteObject(pen);
    }
    SelectObject(dc, old_font);
}

/* 功能：绘制规则列表页：页签、表头、规则行、空状态、滚动条以及终端页的工具栏。 */
static void draw_rules(HDC dc)
{
    static const wchar_t *const headers_forward[7] = {
        L"状态", L"远程端口", L"本地端口", L"模式", L"活跃", L"流量", L"操作"};
    static const wchar_t *const headers_local[7] = {
        L"状态", L"本机端口", L"目标主机 / 端口", L"模式", L"活跃",
        L"流量", L"操作"};
    static const wchar_t *const headers_socks[6] = {
        L"状态", L"本地端口", L"模式", L"活跃", L"流量", L"操作"};
    RECT tab;
    RECT note;
    RECT cell;
    RECT row;
    RECT toggle;
    RECT del;
    RECT empty_rc;
    int compact_empty;
    rule_view view;
    int x[8];
    int forward_count;
    int local_count;
    int socks_count;
    int count;
    int online;
    int columns;
    int compact_actions;
    wchar_t text[160];

    compact_actions = g_layout.rules_body.right - g_layout.rules_body.left <
                      pf_ui_px(580);
    pf_ui_card(dc, g_layout.rules, 0);
    pf_ui_line(dc, g_layout.rules_head.left, g_layout.rules_head.bottom - 1,
               g_layout.rules_head.right, g_layout.rules_head.bottom - 1,
               pf_theme_cur.line);
    pf_ui_line(dc, g_layout.rules_foot.left, g_layout.rules_foot.top,
               g_layout.rules_foot.right, g_layout.rules_foot.top,
               pf_theme_cur.line);

    forward_count = rule_kind_count(PF_RULE_FORWARD);
    local_count = rule_kind_count(PF_RULE_LOCAL);
    socks_count = rule_kind_count(PF_RULE_SOCKS);
    tab = g_layout.rules_head;
    tab.left += pf_ui_px(13);
    if (g_rule_tab != 2) {
        tab.right = tab.left + pf_ui_tab_width(dc, L"远程→本地", forward_count);
        hit_add(HIT_RULE_TAB_FORWARD, tab);
        pf_ui_tab(dc, tab, L"远程→本地", forward_count,
                  g_rule_tab == 0 && !g_forward_dir,
                  g_hover == HIT_RULE_TAB_FORWARD);
        tab.left = tab.right;
        tab.right = tab.left + pf_ui_tab_width(dc, L"本地→远程", local_count);
        hit_add(HIT_RULE_TAB_LOCAL, tab);
        pf_ui_tab(dc, tab, L"本地→远程", local_count,
                  g_rule_tab == 0 && g_forward_dir,
                  g_hover == HIT_RULE_TAB_LOCAL);
        tab.left = tab.right;
        tab.right = tab.left + pf_ui_tab_width(dc, L"SOCKS5", socks_count);
        hit_add(HIT_RULE_TAB_SOCKS, tab);
        pf_ui_tab(dc, tab, L"SOCKS5", socks_count, g_rule_tab == 1,
                  g_hover == HIT_RULE_TAB_SOCKS);
    } else {
        tab.right = g_layout.rules_add.left - pf_ui_px(8);
        pf_ui_text(dc, pf_theme_cur.body_semi, pf_theme_cur.text,
                   L"远程终端", tab, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }

    if (g_rule_tab != 2) {
        if (!g_rule_pending)
            hit_add(HIT_RULE_ADD, g_layout.rules_add);
        pf_ui_button(dc, g_layout.rules_add, L"添加规则", PF_BUTTON_PRIMARY,
                     g_rule_pending ? PF_PART_DISABLED
                                    : control_part(HIT_RULE_ADD));
    }

    if (g_rule_tab == 2) {
        RECT foot = g_layout.rules_foot;
        RECT connection = g_layout.rules_add;
        RECT font_button = g_layout.rules_add;
        RECT description;
        RECT dimensions;
        wchar_t total[64];
        wchar_t font_label[LF_FACESIZE + 24];
        const wchar_t *label = L"连接";
        int enabled = 1;

        connection.left = g_layout.rules_head.right - pf_ui_px(13) -
                          pf_ui_px(92);
        connection.right = g_layout.rules_head.right - pf_ui_px(13);
        connection.top = g_layout.rules_head.top + pf_ui_px(8);
        connection.bottom = g_layout.rules_head.top + pf_ui_px(36);
        if (g_snap.terminal_state == PF_APP_CONNECTING) {
            label = L"取消连接";
        } else if (g_snap.terminal_state == PF_APP_STOPPING) {
            label = L"断开中…";
            enabled = 0;
        } else if (state_connected(g_snap.terminal_state)) {
            label = L"断开终端";
        } else {
            label = L"连接终端";
        }
        if (enabled) hit_add(HIT_TERM_CONNECTION, connection);
        pf_ui_button(dc, connection, label,
                     state_connected(g_snap.terminal_state) ? PF_BUTTON_GHOST : PF_BUTTON_PRIMARY,
                     enabled ? control_part(HIT_TERM_CONNECTION) : PF_PART_DISABLED);
        {
            wchar_t status[512];
            RECT status_rect = g_layout.rules_head;
            status_rect.left += pf_ui_px(100);
            status_rect.right = connection.left - pf_ui_px(8);
            pf_utf8_to_wide(g_snap.terminal_detail, status, 512);
            if (!status[0]) wcscpy(status, L"独立 SSH · 使用主界面当前连接设置");
            pf_ui_text(dc, pf_theme_cur.mono_small,
                       g_snap.terminal_state == PF_APP_FATAL ? pf_theme_cur.amber : pf_theme_cur.muted,
                       status, status_rect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }

        draw_terminal(dc);
        font_button.left = foot.left + pf_ui_px(13);
        font_button.right = font_button.left + pf_ui_px(110);
        font_button.top = foot.top + pf_ui_px(3);
        font_button.bottom = foot.bottom - pf_ui_px(3);
        hit_add(HIT_TERM_FONT, font_button);
        _snwprintf(font_label, LF_FACESIZE + 24, L"字体：%ls %d",
                   g_term_font_name, g_term_font_px);
        pf_ui_button(dc, font_button, font_label, PF_BUTTON_GHOST,
                     control_part(HIT_TERM_FONT));
        font_button.left = font_button.right + pf_ui_px(6);
        font_button.right = font_button.left + pf_ui_px(82);
        hit_add(HIT_TERM_HIGHLIGHT, font_button);
        pf_ui_button(dc, font_button,
                     g_term_highlight ? L"高亮：开" : L"高亮：关",
                     PF_BUTTON_GHOST, control_part(HIT_TERM_HIGHLIGHT));
        font_button.left = font_button.right + pf_ui_px(6);
        font_button.right = font_button.left + pf_ui_px(94);
        hit_add(HIT_TERM_SCHEME, font_button);
        pf_ui_button(dc, font_button,
                     g_term_scheme == 0 ? L"配色：石墨" : L"配色：深海",
                     PF_BUTTON_GHOST, control_part(HIT_TERM_SCHEME));
        font_button.left = font_button.right + pf_ui_px(6);
        font_button.right = font_button.left + pf_ui_px(94);
        hit_add(HIT_TERM_INIT_COLORS, font_button);
        pf_ui_button(dc, font_button, L"初始化配色", PF_BUTTON_GHOST,
                     control_part(HIT_TERM_INIT_COLORS));
        foot.left = font_button.right + pf_ui_px(10);
        foot.right -= pf_ui_px(13);
        description = foot;
        description.right -= pf_ui_px(80);
        dimensions = foot;
        dimensions.left = description.right;
        pf_ui_text(dc, pf_theme_cur.mono_small, pf_theme_cur.muted,
                   L"VT 终端 · 滚轮回看 scrollback", description,
                   DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                       DT_NOPREFIX);
        _snwprintf(total, 64, L"%u × %u", g_term_cols, g_term_rows);
        pf_ui_text(dc, pf_theme_cur.mono_small, pf_theme_cur.muted, total,
                   dimensions, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        return;
    }

    view = rule_view_calc();
    count = rule_filtered_count();
    online = app_online();
    SetRectEmpty(&g_rule_scroll_track);
    SetRectEmpty(&g_rule_scroll_thumb);

    if (g_rule_tab == 1) {
        note = view.note;
        pf_ui_round(dc, note, pf_ui_px(5), pf_theme_cur.chip_bg,
                    pf_theme_cur.line);
        note.left += pf_ui_px(10);
        pf_ui_text(dc, pf_theme_cur.mono_small,
                   g_snap.socks_bind_nonloopback ? pf_theme_cur.amber
                                                 : pf_theme_cur.muted,
                   g_snap.socks_bind_nonloopback
                       ? L"非回环绑定 · 仅支持 CONNECT，暴露风险已写入 WARN 日志"
                       : L"绑定 127.0.0.1 · 仅支持 CONNECT",
                   note, DT_LEFT | DT_VCENTER | DT_SINGLELINE |
                             DT_END_ELLIPSIS | DT_NOPREFIX);
    }

    /* A degraded card can be shorter than the column header plus the empty
       state; give the whole body to the empty state instead. */
    compact_empty = count == 0 &&
                    view.rows.bottom - view.rows.top < pf_ui_px(48);
    empty_rc = compact_empty ? view.content : view.rows;
    if (!compact_empty) {
        rule_columns(view.content, g_rule_tab == 1, x);
        columns = g_rule_tab == 1 ? 6 : 7;
        for (int i = 0; i < columns; i++) {
            int numeric = g_rule_tab == 1 ? (i == 3 || i == 4) : (i == 4 || i == 5);
            int right = numeric || i == columns - 1;
            const wchar_t *const *headers =
                g_rule_tab == 1
                    ? headers_socks
                    : (forward_local_page() ? headers_local : headers_forward);

            /* "操作" sits above right-aligned row buttons; in the compact
               stacked layout the buttons hug the column start instead. */
            if (i == columns - 1 && compact_actions)
                right = 0;
            cell = view.head;
            cell.left = x[i];
            cell.right = x[i + 1];
            cell.left += pf_ui_px(4);
            cell.right -= pf_ui_px(4);
            pf_ui_text(dc, pf_theme_cur.head_sm, pf_theme_cur.table_head,
                       headers[i], cell,
                       (right ? DT_RIGHT : DT_LEFT) | DT_VCENTER |
                           DT_SINGLELINE | DT_NOPREFIX);
        }
        pf_ui_line(dc, view.head.left, view.head.bottom, view.head.right,
                   view.head.bottom, pf_theme_cur.line);
    }

    if (count == 0) {
        if (g_rule_tab == 0) {
            RECT add;

            pf_ui_empty(dc, empty_rc,
                        forward_local_page()
                            ? L"该分类下还没有本地转发规则"
                            : L"该分类下还没有转发规则",
                        forward_local_page()
                            ? L"本机端口经 SSH 转发到远程目标"
                            : L"新建规则后，会话建立时自动启动");
            /* A direct action under the hint, next to the one in the toolbar.
               Skipped when the body is too short to hold it. */
            add.left = (empty_rc.left + empty_rc.right) / 2 - pf_ui_px(44);
            add.right = (empty_rc.left + empty_rc.right) / 2 + pf_ui_px(44);
            add.top = (empty_rc.top + empty_rc.bottom) / 2 + pf_ui_px(34);
            add.bottom = add.top + pf_ui_px(28);
            if (!compact_empty && add.bottom < empty_rc.bottom - pf_ui_px(4)) {
                hit_add(HIT_RULE_ADD_EMPTY, add);
                pf_ui_button(dc, add, L"添加规则", PF_BUTTON_SECONDARY,
                             control_part(HIT_RULE_ADD_EMPTY));
            }
        } else {
            pf_ui_empty(dc, empty_rc, L"该分类下还没有 SOCKS5 规则",
                        L"仅支持一条，创建后本机应用可直接使用代理");
        }
    } else {
        for (int slot = 0; slot < view.visible; slot++) {
            int visible_index = slot + g_rule_scroll;
            int full;
            const pf_app_rule *item;
            int dim;

            if (visible_index >= count)
                break;
            full = rule_filtered_index(visible_index);
            if (full < 0)
                break;
            item = &g_snap.rules[full];
            dim = !online || !item->enabled;

            row = view.rows;
            row.top = view.rows.top + slot * view.row_h;
            row.bottom = row.top + view.row_h;
            if (full == g_row_hover)
                pf_ui_fill(dc, &row, pf_theme_cur.panel_hover);
            if (online && item->enabled && item->bound_port != 0) {
                RECT accent;

                rect_set(&accent, row.left, row.top + pf_ui_px(5),
                         row.left + pf_ui_px(2), row.bottom - pf_ui_px(5));
                pf_ui_round(dc, accent, pf_ui_px(1), pf_theme_cur.lime,
                            PF_COLOR_NONE);
            }
            pf_ui_line(dc, row.left, row.bottom, row.right, row.bottom,
                       pf_theme_cur.line);

            cell = row;
            cell.left = x[0] + pf_ui_px(4);
            cell.right = x[1] - pf_ui_px(4);
            cell.top += pf_ui_px(11);
            cell.bottom -= pf_ui_px(11);
            {
                const wchar_t *label;
                pf_badge_kind kind;

                rule_row_state(item, &label, &kind);
                pf_ui_badge(dc, cell, label, kind);
            }

            if (g_rule_tab == 1) {
                cell = row;
                cell.left = x[1] + pf_ui_px(4);
                cell.right = x[2] - pf_ui_px(4);
                draw_rule_port(dc, cell, item->rule.local_port, L"127.0.0.1",
                               dim);
            } else if (forward_local_page()) {
                wchar_t target[256];

                pf_utf8_to_wide(item->rule.target_host[0]
                                    ? item->rule.target_host
                                    : "127.0.0.1",
                                target, 256);
                cell = row;
                cell.left = x[1] + pf_ui_px(4);
                cell.right = x[2] - pf_ui_px(4);
                draw_rule_port(dc, cell, item->rule.local_port, L"127.0.0.1",
                               dim);
                cell.left = x[2] + pf_ui_px(4);
                cell.right = x[3] - pf_ui_px(4);
                draw_rule_port(dc, cell, item->rule.remote_port, target, dim);
            } else {
                cell = row;
                cell.left = x[1] + pf_ui_px(4);
                cell.right = x[2] - pf_ui_px(4);
                draw_rule_port(dc, cell, item->rule.remote_port, L"0.0.0.0",
                               dim);
                cell.left = x[2] + pf_ui_px(4);
                cell.right = x[3] - pf_ui_px(4);
                draw_rule_port(dc, cell, item->rule.local_port, L"127.0.0.1",
                               dim);
            }

            cell = row;
            cell.left = x[g_rule_tab ? 2 : 3];
            cell.right = x[g_rule_tab ? 3 : 4];
            draw_mode_chip(dc, cell,
                           g_rule_tab == 1 ? 1 : (forward_local_page() ? 2 : 0),
                           dim);

            cell = row;
            cell.left = x[g_rule_tab ? 3 : 4];
            cell.right = x[g_rule_tab ? 4 : 5];
            cell.right -= pf_ui_px(4);
            _snwprintf(text, 160, L"%u", item->active);
            text[159] = L'\0';
            pf_ui_text(dc, pf_theme_cur.mono_small,
                       item->active && online ? pf_theme_cur.text
                                              : pf_theme_cur.faint,
                       text, cell,
                       DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

            cell = row;
            cell.left = x[g_rule_tab ? 4 : 5];
            cell.right = x[g_rule_tab ? 5 : 6];
            cell.right -= pf_ui_px(4);
            format_bytes(item->to_remote + item->to_local, text, 160);
            pf_ui_text(dc, pf_theme_cur.mono_small,
                       (item->to_remote + item->to_local) != 0 && online
                           ? pf_theme_cur.muted
                           : pf_theme_cur.faint,
                       text, cell,
                       DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

            if (compact_actions) {
                int action_left = x[g_rule_tab ? 5 : 6] + pf_ui_px(5);
                int action_width = pf_ui_px(46);
                rect_set(&toggle, action_left, row.top + pf_ui_px(4),
                         action_left + action_width, row.top + pf_ui_px(26));
                rect_set(&del, action_left, row.top + pf_ui_px(32),
                         action_left + action_width, row.top + pf_ui_px(54));
            } else {
                rect_set(&del, x[g_rule_tab ? 5 : 6], row.top + pf_ui_px(9), 0, 0);
                del.right = row.right - pf_ui_px(4);
                del.left = del.right - pf_ui_px(44);
                del.bottom = row.bottom - pf_ui_px(9);
                toggle = del;
                toggle.right = del.left - pf_ui_px(6);
                toggle.left = toggle.right - pf_ui_px(46);
            }

            if (!g_rule_pending)
                hit_add_row(HIT_RULE_TOGGLE, toggle, full);
            pf_ui_button(dc, toggle, item->enabled ? L"停止" : L"启动",
                         PF_BUTTON_TINY,
                         !g_rule_pending && online
                             ? rule_part(HIT_RULE_TOGGLE, full)
                             : PF_PART_DISABLED);
            if (!g_rule_pending)
                hit_add_row(HIT_RULE_DELETE, del, full);
            pf_ui_button(dc, del, L"删除", PF_BUTTON_TINY,
                         g_rule_pending ? PF_PART_DISABLED
                                        : rule_part(HIT_RULE_DELETE, full));
        }

        if (count > view.visible) {
            int max_scroll = count - view.visible;
            int track_h = view.rows.bottom - view.rows.top;
            int thumb_h = track_h * view.visible / count;

            if (thumb_h < pf_ui_px(22))
                thumb_h = pf_ui_px(22);
            if (thumb_h > track_h)
                thumb_h = track_h;
            rect_set(&g_rule_scroll_track, view.rows.right + pf_ui_px(3),
                     view.rows.top, view.rows.right + pf_ui_px(11),
                     view.rows.bottom);
            g_rule_scroll_thumb = g_rule_scroll_track;
            g_rule_scroll_thumb.top += max_scroll > 0
                ? (track_h - thumb_h) * g_rule_scroll / max_scroll : 0;
            g_rule_scroll_thumb.bottom = g_rule_scroll_thumb.top + thumb_h;
            pf_ui_round(dc, g_rule_scroll_track, pf_ui_px(3),
                        pf_theme_cur.panel_2, PF_COLOR_NONE);
            pf_ui_round(dc, g_rule_scroll_thumb, pf_ui_px(3),
                        g_rule_scroll_drag ? pf_theme_cur.lime
                                           : pf_theme_cur.muted,
                        PF_COLOR_NONE);
        } else {
            SetRectEmpty(&g_rule_scroll_track);
            SetRectEmpty(&g_rule_scroll_thumb);
        }
    }

    cell = g_layout.rules_foot;
    cell.left += pf_ui_px(13);
    cell.right -= pf_ui_px(13);
    pf_ui_text(dc, pf_theme_cur.mono_small, pf_theme_cur.faint,
               L"右键规则可编辑、启停或删除", cell,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    if (g_rule_pending) {
        pf_ui_text(dc, pf_theme_cur.mono_small, pf_theme_cur.amber,
                   L"正在应用规则…", cell,
                   DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    } else {
        _snwprintf(text, 160, L"共 %d 条 · %d 条运行", g_snap.rule_total,
                   g_snap.rule_bound);
        text[159] = L'\0';
        pf_ui_text(dc, pf_theme_cur.mono_small, pf_theme_cur.muted, text, cell,
                   DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
}

/* 功能：根据日志级别选择普通、警告或错误文本颜色。 */
static COLORREF log_color(int level)
{
    if (level >= PF_LOG_ERROR)
        return pf_theme_cur.red;
    if (level == PF_LOG_WARN)
        return pf_theme_cur.amber;
    return pf_theme_cur.log_text;
}

/* 功能：核心日志只携带级别，因此根据级别和文本推断筛选分类；警告和错误归入“错误”，
   其余按连接或规则关键字分类，未匹配的记录只在“全部”中显示。 */
static int log_category(int level, const wchar_t *text)
{
    if (level >= PF_LOG_WARN)
        return LOG_FILTER_ERROR;
    if (wcsstr(text, L"SSH") != NULL || wcsstr(text, L"ssh") != NULL ||
        wcsstr(text, L"连接") != NULL || wcsstr(text, L"会话") != NULL ||
        wcsstr(text, L"认证") != NULL || wcsstr(text, L"主机密钥") != NULL)
        return LOG_FILTER_CONN;
    if (wcsstr(text, L"规则") != NULL || wcsstr(text, L"forward:") != NULL ||
        wcsstr(text, L"SOCKS") != NULL)
        return LOG_FILTER_RULE;
    return -1;
}

/* 功能：判断环形日志缓冲区中的指定记录是否符合当前分类筛选。 */
static int log_line_matches(unsigned idx)
{
    if (g_log_filter == LOG_FILTER_ALL)
        return 1;
    return log_category(g_log_level[idx], g_log[idx]) == g_log_filter;
}

/* 功能：日志或筛选条件变化时重建匹配索引缓存，避免每次重绘都遍历环形缓冲区。 */
static void log_matches_update(void)
{
    unsigned total = 0;

    if (!g_log_matches_dirty)
        return;
    for (unsigned i = 0; i < g_log_count; i++) {
        unsigned idx = (g_log_head + i) % PF_UI_LOG_LINES;

        if (log_line_matches(idx))
            g_log_matches[total++] = idx;
    }
    g_log_match_count = total;
    g_log_matches_dirty = 0;
}

/* 功能：绘制日志面板、筛选及复制控件，并按宽度和滚动位置显示匹配的日志。 */
static void draw_console(HDC dc)
{
    RECT rc;
    RECT title;
    RECT chip;
    RECT clear;
    RECT copy;
    RECT toggle;
    RECT body;
    int cy;
    int x;
    static const wchar_t *const filters[4] = {
        L"全部", L"连接", L"规则", L"错误"
    };

    pf_ui_card(dc, g_layout.console, 0);
    pf_ui_line(dc, g_layout.console_head.left, g_layout.console_head.bottom - 1,
               g_layout.console_head.right, g_layout.console_head.bottom - 1,
               pf_theme_cur.line);

    if (g_layout.console.right - g_layout.console.left < pf_ui_px(520)) {
        int left = g_layout.console_head.left + pf_ui_px(12);
        int top = g_layout.console_head.top;
        title = g_layout.console_head;
        title.left = left;
        title.bottom = top + pf_ui_px(34);
        pf_ui_text(dc, pf_theme_cur.body_semi, pf_theme_cur.text,
                   L"诊断日志", title, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        x = left;
        for (unsigned i = 0; i < 4; ++i) {
            rect_set(&chip, x, top + pf_ui_px(36), x + pf_ui_px(48),
                     top + pf_ui_px(60));
            hit_add_row(HIT_LOG_FILTER, chip, (int)i);
            pf_ui_chip(dc, chip, filters[i], g_log_filter == (int)i,
                       g_hover == HIT_LOG_FILTER && g_hover_index == (int)i);
            x += pf_ui_px(52);
        }
        rect_set(&toggle, left, top + pf_ui_px(75), left + pf_ui_px(30),
                 top + pf_ui_px(93));
        hit_add(HIT_LOG_AUTOSCROLL, toggle);
        pf_ui_switch(dc, toggle, g_log_autoscroll, g_hover == HIT_LOG_AUTOSCROLL);
        rect_set(&rc, toggle.right + pf_ui_px(6), top + pf_ui_px(70),
                 toggle.right + pf_ui_px(72), top + pf_ui_px(98));
        pf_ui_text(dc, pf_theme_cur.body_sm, pf_theme_cur.muted,
                   g_log_autoscroll ? L"自动滚动" : L"已暂停", rc,
                   DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        rect_set(&clear, g_layout.console.right - pf_ui_px(54),
                 top + pf_ui_px(72), g_layout.console.right - pf_ui_px(12),
                 top + pf_ui_px(96));
        copy = clear;
        OffsetRect(&copy, -pf_ui_px(48), 0);
        hit_add(HIT_LOG_COPY, copy);
        hit_add(HIT_LOG_CLEAR, clear);
        pf_ui_button(dc, copy, L"复制", PF_BUTTON_TINY, control_part(HIT_LOG_COPY));
        pf_ui_button(dc, clear, L"清空", PF_BUTTON_TINY, control_part(HIT_LOG_CLEAR));
    } else {
    cy = (g_layout.console_head.top + g_layout.console_head.bottom) / 2;
    rect_set(&rc, g_layout.console_head.left + pf_ui_px(13),
             cy - pf_ui_px(3), g_layout.console_head.left + pf_ui_px(19),
             cy + pf_ui_px(3));
    pf_ui_fill(dc, &rc, pf_theme_cur.faint);

    rect_set(&title, g_layout.console_head.left + pf_ui_px(24),
             g_layout.console_head.top, g_layout.console_head.left + pf_ui_px(120),
             g_layout.console_head.bottom);
    title.right = title.left +
                  pf_ui_text_width(dc, pf_theme_cur.mono_semi, L"会话日志");
    pf_ui_text(dc, pf_theme_cur.mono_semi, pf_theme_cur.muted, L"会话日志",
               title, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    x = title.right + pf_ui_px(16);
    for (unsigned i = 0; i < 4; i++) {
        int w = pf_ui_text_width(dc, pf_theme_cur.body_sm, filters[i]) +
                pf_ui_px(18);
        int hovered = g_hover == HIT_LOG_FILTER && g_hover_index == (int)i;

        rect_set(&chip, x, cy - pf_ui_px(10), x + w, cy + pf_ui_px(11));
        hit_add_row(HIT_LOG_FILTER, chip, (int)i);
        pf_ui_chip(dc, chip, filters[i], g_log_filter == (int)i, hovered);
        x += w + pf_ui_px(4);
    }

    rect_set(&clear, g_layout.console_head.right - pf_ui_px(13) - pf_ui_px(40),
             cy - pf_ui_px(11), g_layout.console_head.right - pf_ui_px(13),
             cy + pf_ui_px(11));
    hit_add(HIT_LOG_CLEAR, clear);
    pf_ui_button(dc, clear, L"清空", PF_BUTTON_TINY,
                 control_part(HIT_LOG_CLEAR));

    rect_set(&copy, clear.left - pf_ui_px(6) - pf_ui_px(40),
             cy - pf_ui_px(11), clear.left - pf_ui_px(6), cy + pf_ui_px(11));
    hit_add(HIT_LOG_COPY, copy);
    pf_ui_button(dc, copy, L"复制", PF_BUTTON_TINY,
                 control_part(HIT_LOG_COPY));

    rect_set(&toggle, copy.left - pf_ui_px(14) - pf_ui_px(34),
             cy - pf_ui_px(9), copy.left - pf_ui_px(14), cy + pf_ui_px(9));
    hit_add(HIT_LOG_AUTOSCROLL, toggle);
    pf_ui_switch(dc, toggle, g_log_autoscroll,
                 g_hover == HIT_LOG_AUTOSCROLL);
    rect_set(&rc, toggle.left - pf_ui_px(6) - pf_ui_px(60), cy - pf_ui_px(9),
             toggle.left - pf_ui_px(6), cy + pf_ui_px(9));
    pf_ui_text(dc, pf_theme_cur.body_sm,
               g_log_autoscroll ? pf_theme_cur.muted : pf_theme_cur.amber,
               g_log_autoscroll ? L"自动滚动" : L"已暂停", rc,
               DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    }

    body = g_layout.console_body;
    body.left += pf_ui_px(13);
    body.right -= pf_ui_px(13);
    body.top += pf_ui_px(8);
    body.bottom -= pf_ui_px(8);
    if (g_layout.console.right - g_layout.console.left < pf_ui_px(520)) {
        unsigned end, start;
        int used = 0;
        HGDIOBJ old_font = SelectObject(dc, pf_theme_cur.mono_small);
        log_matches_update();
        if (g_log_match_count == 0) {
            SelectObject(dc, old_font);
            pf_ui_empty(dc, body, L"暂无匹配日志", L"连接与规则事件将在此显示");
            return;
        }
        g_log_offset = clamp_int(g_log_offset, 0, (int)g_log_match_count - 1);
        end = g_log_match_count - (unsigned)g_log_offset;
        start = end;
        while (start > 0) {
            RECT measure = {0, 0, body.right - body.left, 0};
            int h;
            DrawTextW(dc, g_log[g_log_matches[start - 1]], -1, &measure,
                      DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL);
            h = measure.bottom + pf_ui_px(16);
            if (used + h > body.bottom - body.top && start < end)
                break;
            used += h;
            --start;
        }
        {
            int saved = SaveDC(dc);
            int y = body.top;
            IntersectClipRect(dc, body.left, body.top, body.right, body.bottom);
            for (unsigned i = start; i < end; ++i) {
                unsigned idx = g_log_matches[i];
                RECT line = {body.left, y, body.right, y};
                DrawTextW(dc, g_log[idx], -1, &line,
                          DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL);
                pf_ui_text(dc, pf_theme_cur.mono_small, log_color(g_log_level[idx]),
                           g_log[idx], line, DT_LEFT | DT_WORDBREAK |
                           DT_NOPREFIX | DT_EDITCONTROL);
                y = line.bottom + pf_ui_px(16);
            }
            RestoreDC(dc, saved);
        }
        SelectObject(dc, old_font);
        return;
    }
    {
        int line_h = pf_ui_px(18);
        int visible = (body.bottom - body.top) / line_h;
        unsigned total;
        unsigned end;
        unsigned start;

        log_matches_update();
        total = g_log_match_count;
        if (total == 0) {
            pf_ui_empty(dc, g_layout.console_body,
                        g_log_count == 0 ? L"暂无日志" : L"该过滤下暂无日志",
                        g_log_count == 0 ? L"会话开始后此处滚动输出运行日志"
                                         : L"切换到「全部」查看完整日志");
            return;
        }
        if (visible < 1)
            visible = 1;
        if (g_log_offset > (int)total - visible)
            g_log_offset = (int)total - visible;
        if (g_log_offset < 0)
            g_log_offset = 0;
        end = total - (unsigned)g_log_offset;
        start = end > (unsigned)visible ? end - (unsigned)visible : 0;
        for (unsigned i = start; i < end; i++) {
            unsigned idx = g_log_matches[i];
            RECT line = body;

            line.top = body.top + (int)(i - start) * line_h;
            line.bottom = line.top + line_h;
            pf_ui_text(dc, pf_theme_cur.mono, log_color(g_log_level[idx]),
                       g_log[idx], line,
                       DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
                       DT_NOPREFIX);
        }
        if (!g_log_autoscroll) {
            RECT hint = body;

            hint.top = hint.bottom - line_h;
            pf_ui_text(dc, pf_theme_cur.mono_small, pf_theme_cur.amber,
                       L"已暂停自动滚动 · 滚轮查看历史", hint,
                       DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
    }
}

/* 功能：绘制底部状态栏中的会话状态、运行库信息、主机密钥文件提示和时钟。 */
static void draw_status(HDC dc)
{
    RECT rc;
    RECT dot;
    RECT sep;
    RECT clock_rc;
    wchar_t clock[32];
    SYSTEMTIME now;
    COLORREF state_color;
    const wchar_t *state_text;
    int x;
    int hint_left;

    switch (g_snap.state) {
    case PF_APP_ONLINE:
        state_color = pf_theme_cur.green;
        state_text = L"隧道在线";
        break;
    case PF_APP_CONNECTING:
        state_color = pf_theme_cur.amber;
        state_text = L"正在连接";
        break;
    case PF_APP_RETRYING:
        state_color = pf_theme_cur.amber;
        state_text = L"正在重连";
        break;
    case PF_APP_STOPPING:
        state_color = pf_theme_cur.muted;
        state_text = L"正在停止";
        break;
    case PF_APP_FATAL:
        state_color = pf_theme_cur.red;
        state_text = L"连接异常";
        break;
    default:
        state_color = pf_theme_cur.dot_off;
        state_text = L"隧道离线";
        break;
    }

    pf_ui_fill(dc, &g_layout.status, pf_theme_cur.bg_soft);
    pf_ui_line(dc, g_layout.status.left, g_layout.status.top,
               g_layout.status.right, g_layout.status.top, pf_theme_cur.line);

    rect_set(&dot, g_layout.status.left + pf_ui_px(14),
             (g_layout.status.top + g_layout.status.bottom) / 2 - pf_ui_px(2),
             0, 0);
    dot.right = dot.left + pf_ui_px(5);
    dot.bottom = dot.top + pf_ui_px(5);
    pf_ui_fill(dc, &dot, state_color);

    x = g_layout.status.left + pf_ui_px(24);
    rect_set(&rc, x, g_layout.status.top, x + pf_ui_px(64),
             g_layout.status.bottom);
    pf_ui_text(dc, pf_theme_cur.body_sm, state_color, state_text, rc,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    x = rc.right + pf_ui_px(8);
    rect_set(&rc, x, g_layout.status.top, x + pf_ui_px(12),
             g_layout.status.bottom);
    rect_set(&sep, (rc.left + rc.right) / 2,
             (g_layout.status.top + g_layout.status.bottom) / 2 - pf_ui_px(6),
             (rc.left + rc.right) / 2 + pf_ui_px(1),
             (g_layout.status.top + g_layout.status.bottom) / 2 + pf_ui_px(6));
    pf_ui_fill(dc, &sep, pf_theme_cur.line_2);

    x = rc.right + pf_ui_px(9);
    rect_set(&clock_rc, g_layout.status.right - pf_ui_px(14) - pf_ui_px(156),
             g_layout.status.top, g_layout.status.right - pf_ui_px(14),
             g_layout.status.bottom);
    /* The host-key hint is right aligned and always drawn in full, so the
       runtime description on its left shrinks instead of the hint. */
    hint_left = clock_rc.left - pf_ui_px(20) -
                pf_ui_text_width(dc, pf_theme_cur.mono_small,
                                 L"known_hosts: %USERPROFILE%\\.ssh\\known_hosts");
    if (hint_left < x + pf_ui_px(24))
        hint_left = x + pf_ui_px(24);
    rect_set(&rc, x, g_layout.status.top, hint_left - pf_ui_px(8),
             g_layout.status.bottom);
    pf_ui_text(dc, pf_theme_cur.mono_small, pf_theme_cur.muted,
               L"libssh 0.11.3 · mbedTLS · IOCP 数据面", rc,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
               DT_NOPREFIX);

    GetLocalTime(&now);
    _snwprintf(clock, sizeof(clock) / sizeof(clock[0]),
               L"%04u/%02u/%02u %02u:%02u:%02u", now.wYear, now.wMonth,
               now.wDay, now.wHour, now.wMinute, now.wSecond);
    clock[(sizeof(clock) / sizeof(clock[0])) - 1] = L'\0';
    pf_ui_text(dc, pf_theme_cur.mono_small, pf_theme_cur.muted, clock, clock_rc,
               DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    rect_set(&rc, clock_rc.left - pf_ui_px(12), g_layout.status.top,
             clock_rc.left - pf_ui_px(4), g_layout.status.bottom);
    rect_set(&sep, (rc.left + rc.right) / 2,
             (g_layout.status.top + g_layout.status.bottom) / 2 - pf_ui_px(6),
             (rc.left + rc.right) / 2 + pf_ui_px(1),
             (g_layout.status.top + g_layout.status.bottom) / 2 + pf_ui_px(6));
    pf_ui_fill(dc, &sep, pf_theme_cur.line_2);

    rect_set(&rc, hint_left, g_layout.status.top, clock_rc.left - pf_ui_px(20),
             g_layout.status.bottom);
    pf_ui_text(dc, pf_theme_cur.mono_small, pf_theme_cur.faint,
               L"known_hosts: %USERPROFILE%\\.ssh\\known_hosts", rc,
               DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
               DT_NOPREFIX);
}

/* 功能：将 SOCKS 累计字节数按 1024 进位格式化为带单位的流量文本。 */
static void socks_format_bytes(wchar_t *out, size_t capacity,
                               unsigned long long bytes)
{
    if (bytes < 1024ULL)
        _snwprintf(out, capacity, L"%llu B", bytes);
    else if (bytes < 1024ULL * 1024ULL)
        _snwprintf(out, capacity, L"%.1f KB", (double)bytes / 1024.0);
    else if (bytes < 1024ULL * 1024ULL * 1024ULL)
        _snwprintf(out, capacity, L"%.1f MB",
                   (double)bytes / (1024.0 * 1024.0));
    else
        _snwprintf(out, capacity, L"%.2f GB",
                   (double)bytes / (1024.0 * 1024.0 * 1024.0));
    if (capacity > 0)
        out[capacity - 1] = L'\0';
}

/* 功能：绘制 SOCKS 输入框，按需遮蔽密码，并在获得焦点时显示末尾的闪烁光标。 */
static void socks_input_box(HDC dc, RECT rc, int field,
                            const wchar_t *placeholder, int mask)
{
    wchar_t hidden[130];
    const wchar_t *shown;
    int focused = g_socks_focus == field;

    if (mask) {
        size_t length = wcslen(g_socks_password);

        if (length >= sizeof(hidden) / sizeof(hidden[0]))
            length = sizeof(hidden) / sizeof(hidden[0]) - 1;
        for (size_t i = 0; i < length; i++)
            hidden[i] = 0x2022;
        hidden[length] = L'\0';
        shown = hidden;
    } else {
        shown = socks_field_buffer(field);
    }
    RECT text_rc = rc;
    int width, caret_x;
    g_socks_field_content[field] = rc;
    OffsetRect(&g_socks_field_content[field], 0,
               g_socks_scroll - g_socks_scroll_view.top);
    text_rc.left += pf_ui_px(10);
    text_rc.right -= pf_ui_px(10);
    width = pf_ui_text_width(dc, pf_theme_cur.connection_input, shown);
    if (focused && shown[0] != L'\0') {
        /* This editor appends at the end: show the suffix while editing,
           not an ellipsis that hides both new characters and the caret. */
        pf_ui_input(dc, rc, L"", L"", 1, focused);
        pf_ui_text(dc, pf_theme_cur.connection_input, pf_theme_cur.text, shown,
                   text_rc, (width > text_rc.right - text_rc.left ? DT_RIGHT : DT_LEFT) |
                            DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    } else {
        pf_ui_input(dc, rc, shown, placeholder, 1, focused);
    }
    if (focused && g_caret_on && text_rc.right > text_rc.left) {
        caret_x = min(text_rc.left + width, text_rc.right) + pf_ui_px(1);
        pf_ui_line(dc, caret_x, rc.top + pf_ui_px(8), caret_x,
                   rc.bottom - pf_ui_px(8), pf_theme_cur.lime);
    }
}

/* 功能：使用小号界面字体和指定颜色绘制 SOCKS 配置标签。 */
static void socks_label(HDC dc, RECT rc, const wchar_t *text, COLORREF color)
{
    pf_ui_text(dc, pf_theme_cur.body_sm, color, text, rc,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

/* 功能：在 SOCKS 服务统计单元格中上下排列并绘制标签与数值。 */
static void socks_stat(HDC dc, RECT cell, const wchar_t *label,
                       const wchar_t *value)
{
    RECT top = cell;
    RECT bottom = cell;

    top.bottom = top.top + pf_ui_px(16);
    bottom.top = top.bottom + pf_ui_px(2);
    pf_ui_text(dc, pf_theme_cur.mono_small, pf_theme_cur.faint, label, top,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    pf_ui_text(dc, pf_theme_cur.stat_sm, pf_theme_cur.text, value, bottom,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
               DT_NOPREFIX);
}

/* 功能：绘制 SOCKS5 服务状态、流量统计、可滚动配置表单及保存按钮，更新命中区域。 */
static void draw_socks_page(HDC dc)
{
    static const wchar_t *const exit_labels[2] = {L"SSH 隧道", L"本机直连"};
    RECT card = g_layout.rules;
    RECT head, badge, rc, strip, cell, seg, sw, input, hint;
    RECT apply_rc, form_clip;
    int pad = pf_ui_px(18);
    int gap = pf_ui_px(16);
    int label_h = pf_ui_px(16);
    int input_h = pf_ui_px(34);
    int row_gap = pf_ui_px(14);
    int col_w;
    int left_x, right_x, form_right;
    int y, saved_dc, view_h, track_h, thumb_h;
    int title_w;
    const wchar_t *service_state;
    pf_badge_kind service_kind;
    wchar_t text[64];
    wchar_t traffic[32];
    unsigned long long moved = g_snap.socks_server_to_target +
                               g_snap.socks_server_to_client;

    pf_ui_card(dc, card, 0);
    left_x = card.left + pad;
    form_right = card.right - pad - pf_ui_px(12);
    col_w = (form_right - left_x - gap) / 2;
    right_x = left_x + col_w + gap;

    /* Header: title, state badge, enable switch. */
    title_w = pf_ui_text_width(dc, pf_theme_cur.body_semi, L"SOCKS5 服务");
    rect_set(&head, left_x, card.top + pf_ui_px(13), card.right - pad,
             card.top + pf_ui_px(47));
    pf_ui_text(dc, pf_theme_cur.body_semi, pf_theme_cur.text, L"SOCKS5 服务",
               head, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    if (g_snap.socks_server_listening) {
        service_state = L"监听中";
        service_kind = PF_BADGE_ON;
    } else if (g_snap.socks_server_enabled) {
        service_state = L"启动失败";
        service_kind = PF_BADGE_ERROR;
    } else {
        service_state = L"未启用";
        service_kind = PF_BADGE_GHOST;
    }
    rect_set(&badge, head.left + title_w + pf_ui_px(12),
             head.top + pf_ui_px(4),
             min(head.left + title_w + pf_ui_px(12) + pf_ui_px(120),
                 head.right - pf_ui_px(118)),
             head.bottom - pf_ui_px(4));
    pf_ui_badge(dc, badge, service_state, service_kind);

    rect_set(&sw, head.right - pf_ui_px(40), head.top + pf_ui_px(9),
             head.right, head.bottom - pf_ui_px(9));
    hit_add(HIT_SOCKS_ENABLE, sw);
    pf_ui_switch(dc, sw, g_socks_enabled, g_hover == HIT_SOCKS_ENABLE);
    rect_set(&rc, sw.left - pf_ui_px(70), sw.top, sw.left - pf_ui_px(8),
             sw.bottom);
    socks_label(dc, rc, L"启用", pf_theme_cur.muted);

    /* Statistics strip. */
    rect_set(&strip, left_x, head.bottom + pf_ui_px(8), card.right - pad,
             head.bottom + pf_ui_px(8) + pf_ui_px(74));
    pf_ui_round(dc, strip, pf_theme_cur.radius_card, pf_theme_cur.panel_2,
                pf_theme_cur.line);

    _snwprintf(text, 64, L"%hs:%u", g_snap.socks_server_bind,
               (unsigned)g_snap.socks_server_port);
    text[63] = L'\0';
    cell = strip;
    cell.left += pf_ui_px(16);
    cell.right = strip.left + (strip.right - strip.left) / 5;
    socks_stat(dc, cell, L"服务地址", text);
    cell = strip;
    cell.left = strip.left + (strip.right - strip.left) / 5;
    cell.right = strip.left + (strip.right - strip.left) * 2 / 5;
    _snwprintf(text, 64, L"%u", g_snap.socks_server_active);
    socks_stat(dc, cell, L"活跃连接", text);
    cell.left = strip.left + (strip.right - strip.left) * 2 / 5;
    cell.right = strip.left + (strip.right - strip.left) * 3 / 5;
    _snwprintf(text, 64, L"%u", g_snap.socks_server_total);
    socks_stat(dc, cell, L"累计连接", text);
    cell.left = strip.left + (strip.right - strip.left) * 3 / 5;
    cell.right = strip.left + (strip.right - strip.left) * 4 / 5;
    _snwprintf(text, 64, L"%u", g_snap.socks_server_rejected);
    socks_stat(dc, cell, L"拒绝", text);
    cell.left = strip.left + (strip.right - strip.left) * 4 / 5;
    cell.right = strip.right - pf_ui_px(16);
    socks_format_bytes(traffic, 32, moved);
    socks_stat(dc, cell, L"流量", traffic);

    /* Keep the service summary and apply action fixed; scroll only the form. */
    rect_set(&apply_rc, card.right - pad - pf_ui_px(132),
             card.bottom - pf_ui_px(14) - pf_ui_px(34),
             card.right - pad, card.bottom - pf_ui_px(14));
    rect_set(&form_clip, left_x, strip.bottom + pf_ui_px(8), form_right,
             apply_rc.top - pf_ui_px(6));
    g_socks_scroll_view = form_clip;
    g_socks_scroll_max = form_clip.bottom > form_clip.top
                             ? max(0, pf_ui_px(326) -
                                         (form_clip.bottom - form_clip.top))
                             : pf_ui_px(310);
    if (g_socks_scroll > g_socks_scroll_max)
        g_socks_scroll = g_socks_scroll_max;
    if (g_socks_scroll < 0)
        g_socks_scroll = 0;
    if (g_socks_scroll_max > 0) {
        rect_set(&g_socks_scroll_track, form_right + pf_ui_px(2),
                 form_clip.top, card.right - pad - pf_ui_px(2),
                 form_clip.bottom);
    } else {
        SetRectEmpty(&g_socks_scroll_track);
        SetRectEmpty(&g_socks_scroll_thumb);
    }
    saved_dc = SaveDC(dc);
    IntersectClipRect(dc, form_clip.left, form_clip.top,
                      form_clip.right, form_clip.bottom);

    /* Row 0: bind address and port. */
    y = strip.bottom + pf_ui_px(16) - g_socks_scroll;
    rect_set(&rc, left_x, y, left_x + col_w, y + label_h);
    socks_label(dc, rc, L"绑定地址", pf_theme_cur.muted);
    rect_set(&input, left_x, rc.bottom + pf_ui_px(4), left_x + col_w,
             rc.bottom + pf_ui_px(4) + input_h);
    hit_add_clipped(HIT_SOCKS_FIELD_BIND, input, &form_clip);
    socks_input_box(dc, input, SOCKS_FIELD_BIND, L"127.0.0.1", 0);
    rect_set(&hint, input.left, input.bottom + pf_ui_px(2), input.right,
             input.bottom + pf_ui_px(16));
    pf_ui_text(dc, pf_theme_cur.mono_small, pf_theme_cur.faint,
               L"0.0.0.0 表示允许其它机器连接", hint,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    rect_set(&rc, right_x, y, right_x + col_w, y + label_h);
    socks_label(dc, rc, L"端口", pf_theme_cur.muted);
    rect_set(&input, right_x, rc.bottom + pf_ui_px(4),
             right_x + pf_ui_px(120), rc.bottom + pf_ui_px(4) + input_h);
    hit_add_clipped(HIT_SOCKS_FIELD_PORT, input, &form_clip);
    socks_input_box(dc, input, SOCKS_FIELD_PORT, L"1080", 0);

    /* Row 1: exit mode and authentication. */
    y = input.bottom + pf_ui_px(16) + row_gap;
    rect_set(&rc, left_x, y, left_x + col_w, y + label_h);
    socks_label(dc, rc, L"出口方式", pf_theme_cur.muted);
    rect_set(&seg, left_x, rc.bottom + pf_ui_px(4), left_x + pf_ui_px(220),
             rc.bottom + pf_ui_px(4) + pf_ui_px(32));
    {
        RECT half = seg;

        half.right = (seg.left + seg.right) / 2;
        hit_add_clipped(HIT_SOCKS_EXIT_SSH, half, &form_clip);
        half = seg;
        half.left = (seg.left + seg.right) / 2;
        hit_add_clipped(HIT_SOCKS_EXIT_DIRECT, half, &form_clip);
    }
    pf_ui_segment(dc, seg, exit_labels, 2, g_socks_exit ? 1 : 0,
                  g_hover == HIT_SOCKS_EXIT_SSH ? 0
                                               : (g_hover == HIT_SOCKS_EXIT_DIRECT
                                                      ? 1 : -1));

    rect_set(&rc, right_x, y, right_x + col_w, y + label_h);
    socks_label(dc, rc, L"认证", pf_theme_cur.muted);
    rect_set(&sw, right_x, rc.bottom + pf_ui_px(9), right_x + pf_ui_px(40),
             rc.bottom + pf_ui_px(31));
    hit_add_clipped(HIT_SOCKS_AUTH, sw, &form_clip);
    pf_ui_switch(dc, sw, g_socks_auth, g_hover == HIT_SOCKS_AUTH);
    rect_set(&rc, sw.right + pf_ui_px(10), sw.top, right_x + col_w, sw.bottom);
    socks_label(dc, rc, L"用户名 / 密码（RFC 1929）", pf_theme_cur.muted);

    /* Row 2: credentials. */
    y = seg.bottom + pf_ui_px(16) + row_gap - pf_ui_px(8);
    rect_set(&rc, left_x, y, left_x + col_w, y + label_h);
    socks_label(dc, rc, L"用户名", pf_theme_cur.muted);
    rect_set(&input, left_x, rc.bottom + pf_ui_px(4), left_x + col_w,
             rc.bottom + pf_ui_px(4) + input_h);
    if (g_socks_auth) {
        hit_add_clipped(HIT_SOCKS_FIELD_USER, input, &form_clip);
        socks_input_box(dc, input, SOCKS_FIELD_USER, L"可选", 0);
    } else {
        g_socks_field_content[SOCKS_FIELD_USER] = input;
        OffsetRect(&g_socks_field_content[SOCKS_FIELD_USER], 0,
                   g_socks_scroll - form_clip.top);
        pf_ui_input(dc, input, g_socks_user, L"未启用认证", 1, 0);
    }

    rect_set(&rc, right_x, y, right_x + col_w, y + label_h);
    socks_label(dc, rc, L"密码", pf_theme_cur.muted);
    rect_set(&input, right_x, rc.bottom + pf_ui_px(4), right_x + col_w,
             rc.bottom + pf_ui_px(4) + input_h);
    if (g_socks_auth) {
        hit_add_clipped(HIT_SOCKS_FIELD_PASS, input, &form_clip);
        socks_input_box(dc, input, SOCKS_FIELD_PASS, L"必填", 1);
    } else {
        g_socks_field_content[SOCKS_FIELD_PASS] = input;
        OffsetRect(&g_socks_field_content[SOCKS_FIELD_PASS], 0,
                   g_socks_scroll - form_clip.top);
        pf_ui_input(dc, input, L"", L"未启用认证", 1, 0);
    }

    /* Row 3: IP allow list. */
    y = input.bottom + pf_ui_px(16) + row_gap - pf_ui_px(8);
    rect_set(&rc, left_x, y, form_right, y + label_h);
    socks_label(dc, rc, L"IP 白名单", pf_theme_cur.muted);
    rect_set(&input, left_x, rc.bottom + pf_ui_px(4), form_right,
             rc.bottom + pf_ui_px(4) + input_h);
    hit_add_clipped(HIT_SOCKS_FIELD_ALLOW, input, &form_clip);
    socks_input_box(dc, input, SOCKS_FIELD_ALLOW,
                    L"留空允许所有来源；支持 IP 或 CIDR，逗号分隔", 0);

    rect_set(&hint, input.left, input.bottom + pf_ui_px(3),
             form_right, input.bottom + pf_ui_px(19));
    pf_ui_text(dc, pf_theme_cur.mono_small, pf_theme_cur.faint,
               L"示例：192.168.1.0/24, 10.0.0.5, 2001:db8::/32", hint,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    if (saved_dc != 0)
        RestoreDC(dc, saved_dc);
    if (g_socks_scroll_max > 0) {
        view_h = g_socks_scroll_view.bottom - g_socks_scroll_view.top;
        track_h = g_socks_scroll_track.bottom - g_socks_scroll_track.top;
        thumb_h = view_h > 0
                      ? track_h * view_h / (view_h + g_socks_scroll_max)
                      : track_h;
        if (thumb_h < pf_ui_px(24)) thumb_h = pf_ui_px(24);
        if (thumb_h > track_h) thumb_h = track_h;
        g_socks_scroll_thumb = g_socks_scroll_track;
        g_socks_scroll_thumb.bottom = g_socks_scroll_thumb.top + thumb_h;
        g_socks_scroll_thumb.top += g_socks_scroll_max > 0
            ? (track_h - thumb_h) * g_socks_scroll / g_socks_scroll_max : 0;
        g_socks_scroll_thumb.bottom = g_socks_scroll_thumb.top + thumb_h;
        pf_ui_round(dc, g_socks_scroll_track, pf_ui_px(3),
                    pf_theme_cur.panel_2, PF_COLOR_NONE);
        pf_ui_round(dc, g_socks_scroll_thumb, pf_ui_px(3),
                    g_socks_scroll_drag ? pf_theme_cur.lime
                                        : pf_theme_cur.muted,
                    PF_COLOR_NONE);
    }

    /* Footer stays visible while the form above scrolls. */
    hit_add(HIT_SOCKS_APPLY, apply_rc);
    pf_ui_button(dc, apply_rc, L"保存并应用", PF_BUTTON_PRIMARY,
                 control_part(HIT_SOCKS_APPLY));

    rect_set(&hint, left_x, apply_rc.top,
             apply_rc.left - pf_ui_px(16), apply_rc.bottom);
    pf_ui_text(dc, pf_theme_cur.mono_small, pf_theme_cur.faint,
               L"SSH 隧道出口需要先连接会话；密码经 DPAPI 加密保存", hint,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
               DT_NOPREFIX);
}

/* 功能：绘制工作区页签，并按当前选中页绘制规则、终端、日志、SOCKS 或设置内容。 */
static void draw_page_pane(HDC dc)
{
    draw_workspace_tabs(dc);
    if (g_rule_tab == 6) {
        settings_draw(dc);
    } else if (g_rule_tab == 5) {
        draw_console(dc);
    } else if (g_rule_tab == 4) {
        draw_socks_page(dc);
    } else {
        if (g_rule_tab < 2)
            draw_hero(dc);
        if (g_rule_tab != 3)
            draw_rules(dc);
    }

}

/* 功能：按面板类型返回工作区或侧栏/状态栏背景色。 */
static COLORREF pane_background(int pane)
{
    return pane == PF_PANE_PAGE
               ? pf_theme_cur.bg
               : pf_theme_cur.bg_soft;
}

/* 功能：沿控件圆角内侧绘制两条单像素键盘焦点轮廓；使用面板最新命中表定位，
   确保按钮滚动或重新布局后焦点环仍对齐。 */
static void draw_focus_ring(HDC dc, int pane)
{
    RECT rc;
    int radius = pf_theme_cur.radius_button;

    if (!kb_focus_visible() || !kb_focus_rect(pane, &rc))
        return;
    if (radius < 3)
        radius = 3;
    InflateRect(&rc, -2, -2);
    pf_ui_round(dc, rc, radius - 2, PF_COLOR_NONE, pf_theme_cur.lime);
    InflateRect(&rc, -1, -1);
    pf_ui_round(dc, rc, radius > 3 ? radius - 3 : 1, PF_COLOR_NONE,
                pf_theme_cur.lime);
}

/* 功能：重建面板命中表并双缓冲绘制失效区域；平移缓冲原点以沿用主窗口坐标。 */
static void paint_pane(HWND window, int pane)
{
    PAINTSTRUCT ps;
    pf_ui_buffer buffer;

    BeginPaint(window, &ps);
    if (ps.rcPaint.right <= ps.rcPaint.left ||
        ps.rcPaint.bottom <= ps.rcPaint.top) {
        EndPaint(window, &ps);
        return;
    }
    g_hit_pane = pane;
    hit_reset();
    if (pf_ui_buffer_begin(ps.hdc, &ps.rcPaint, pane_background(pane),
                           &buffer)) {
        SetViewportOrgEx(buffer.dc,
                         -(g_pane_rects[pane].left + ps.rcPaint.left),
                         -(g_pane_rects[pane].top + ps.rcPaint.top), NULL);
        switch (pane) {
        case PF_PANE_RAIL:
            pf_ui_line(buffer.dc, g_layout.rail.right - 1, g_layout.rail.top,
                       g_layout.rail.right - 1, g_layout.rail.bottom,
                       pf_theme_cur.line);
            draw_connection_page(buffer.dc);
            draw_session_details(buffer.dc);
            break;
        case PF_PANE_PAGE:
            draw_page_pane(buffer.dc);
            break;
        default:
            draw_status(buffer.dc);
            break;
        }
        draw_focus_ring(buffer.dc, pane);
        /* BitBlt source coordinates are logical and would be moved by the
           viewport origin, so it is reset before the buffer is blitted. */
        SetViewportOrgEx(buffer.dc, 0, 0, NULL);
        pf_ui_buffer_end(&buffer, &ps.rcPaint);
    }
    EndPaint(window, &ps);
}

/* 功能：处理绘制面板的大小变化与重绘消息，将鼠标命中穿透给下方主窗口。 */
static LRESULT CALLBACK pane_proc(HWND window, UINT message, WPARAM wparam,
                                  LPARAM lparam)
{
    switch (message) {
    case WM_NCHITTEST:
        /* Mouse input belongs to the shell window below; the panes only draw. */
        return HTTRANSPARENT;
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        InvalidateRect(window, NULL, FALSE);
        return 0;
    case WM_PAINT:
        paint_pane(window,
                   (int)(INT_PTR)GetWindowLongPtrW(window, GWLP_USERDATA));
        return 0;
    default:
        return DefWindowProcW(window, message, wparam, lparam);
    }
}

/* 功能：复制宽字符串到堆内存，调用方负责释放；分配失败返回 NULL。 */
static wchar_t *dup_wide(const wchar_t *text)
{
    size_t chars = wcslen(text) + 1;
    wchar_t *copy = malloc(chars * sizeof(wchar_t));

    if (copy != NULL)
        memcpy(copy, text, chars * sizeof(wchar_t));
    return copy;
}

/* 功能：向界面环形日志缓冲区追加记录，满时丢弃最早记录，并更新筛选缓存与滚动位置。 */
static void log_append(int level, const wchar_t *text)
{
    unsigned idx;

    if (text == NULL)
        return;
    if (g_log_count == PF_UI_LOG_LINES) {
        free(g_log[g_log_head]);
        g_log_head = (g_log_head + 1) % PF_UI_LOG_LINES;
        g_log_count--;
    }
    idx = (g_log_head + g_log_count) % PF_UI_LOG_LINES;
    g_log[idx] = dup_wide(text);
    if (g_log[idx] == NULL)
        return;
    g_log_level[idx] = level;
    g_log_count++;
    g_log_matches_dirty = 1;
    if (!g_log_autoscroll &&
        (g_log_filter == LOG_FILTER_ALL ||
         log_category(level, text) == g_log_filter))
        g_log_offset++;
    if (g_layout.client.right > 0)
        InvalidateRect(g_window, &g_layout.console_body, FALSE);
}

/* 功能：释放所有界面日志字符串并重置日志计数、滚动偏移和筛选缓存。 */
static void free_log(void)
{
    for (unsigned i = 0; i < PF_UI_LOG_LINES; i++) {
        free(g_log[i]);
        g_log[i] = NULL;
    }
    g_log_head = 0;
    g_log_count = 0;
    g_log_offset = 0;
    g_log_match_count = 0;
    g_log_matches_dirty = 1;
}

/* 功能：将当前筛选条件下的全部匹配日志按从旧到新的顺序复制到剪贴板，成功返回 1；
   日志面板为只读，复制是该面板导出诊断内容的方式。 */
static int ui_log_copy(void)
{
    size_t chars = 0;
    wchar_t *joined;
    wchar_t *cursor;
    HGLOBAL memory;
    wchar_t *dst;
    int copied = 0;
    int first = 1;

    log_matches_update();
    for (unsigned i = 0; i < g_log_match_count; i++) {
        unsigned idx = g_log_matches[i];

        chars += wcslen(g_log[idx]) + 2;
    }
    if (chars == 0) {
        MessageBeep(MB_ICONINFORMATION);
        return 0;
    }
    joined = malloc((chars + 1) * sizeof(wchar_t));
    if (joined == NULL)
        return 0;
    cursor = joined;
    for (unsigned i = 0; i < g_log_match_count; i++) {
        unsigned idx = g_log_matches[i];
        size_t n;

        n = wcslen(g_log[idx]);
        /* One separator between kept lines only: filtered-out lines must not
           leave trailing or doubled blank rows in the pasted text. */
        if (!first) {
            *cursor++ = L'\r';
            *cursor++ = L'\n';
        }
        first = 0;
        memcpy(cursor, g_log[idx], n * sizeof(wchar_t));
        cursor += n;
    }
    *cursor = L'\0';

    memory = GlobalAlloc(GMEM_MOVEABLE,
                         (SIZE_T)(cursor - joined + 1) * sizeof(wchar_t));
    if (memory != NULL) {
        dst = GlobalLock(memory);
        if (dst != NULL) {
            memcpy(dst, joined, (size_t)(cursor - joined + 1) * sizeof(wchar_t));
            GlobalUnlock(memory);
            if (OpenClipboard(g_window)) {
                if (EmptyClipboard() &&
                    SetClipboardData(CF_UNICODETEXT, memory))
                    copied = 1;
                CloseClipboard();
            }
        }
        if (!copied)
            GlobalFree(memory);
    }
    free(joined);
    if (!copied)
        MessageBeep(MB_ICONWARNING);
    return copied;
}

/* 功能：将宽字符终端输出转换为 UTF-8 后送入终端解析器，清除选区并请求重绘。 */
static void term_append(int kind, const wchar_t *text)
{
    (void)kind;
    if (text == NULL || text[0] == L'\0')
        return;
    ui_terminal_ensure();
    if (g_terminal != NULL) {
        char utf8[4096];
        int bytes = WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8,
                                        (int)sizeof(utf8), NULL, NULL);
        if (bytes > 1) {
            ui_terminal_clear_selection();
            pf_terminal_feed(g_terminal, utf8, (size_t)bytes - 1);
            InvalidateRect(g_window, &g_layout.rules_body, FALSE);
        }
    }
}

/* 功能：销毁本地终端对象并重置选区、Shell 请求标志及回滚位置。 */
static void free_term(void)
{
    ui_terminal_clear_selection();
    pf_terminal_destroy(g_terminal);
    g_terminal = NULL;
    g_terminal_shell_requested = 0;
    g_term_scroll = 0;
}

/* 功能：询问关闭方式并返回取消、托盘或退出结果；选择托盘时隐藏窗口并显示提示。 */
int pf_ui_close_ask(void)
{
    int choice;

    if (g_quit_forced)
        return PF_UI_CLOSE_QUIT;
    choice = close_confirm(shell_window());
    if (choice == CLOSE_HIT_CANCEL)
        return PF_UI_CLOSE_CANCEL;
    if (choice == CLOSE_HIT_TRAY) {
        ShowWindow(shell_window(), SW_HIDE);
        pf_tray_balloon(L"端口转发系统", L"已最小化到托盘，转发继续运行。");
        return PF_UI_CLOSE_TRAY;
    }
    g_quit_forced = 1;
    return PF_UI_CLOSE_QUIT;
}

/* 功能：关闭应用后台工作，并释放消息队列中尚未处理的日志和终端数据包。 */
void pf_ui_shutdown(void)
{
    MSG message;

    pf_app_shutdown();
    while (PeekMessageW(&message, g_window, PF_WM_APP_LOG, PF_WM_APP_LOG,
                       PM_REMOVE))
        free((wchar_t *)message.lParam);
    while (PeekMessageW(&message, g_window, PF_WM_APP_TERM, PF_WM_APP_TERM,
                       PM_REMOVE))
        free((wchar_t *)message.lParam);
    while (PeekMessageW(&message, g_window, PF_WM_APP_TERM_RAW,
                       PF_WM_APP_TERM_RAW, PM_REMOVE))
        free((pf_term_packet *)message.lParam);
}

/* 功能：应用新的 DPI，按需重建终端字体、重新布局及调整终端尺寸，最后请求重绘。 */
void pf_ui_apply_dpi(UINT dpi)
{
    if (pf_theme_set_dpi(dpi)) {
        if (g_term_font != NULL) {
            DeleteObject(g_term_font);
            g_term_font = NULL;
            terminal_font_get();
        }
        layout_window();
        terminal_schedule_resize();
    }
    InvalidateRect(g_window, NULL, FALSE);
}

/* 功能：处理关闭请求，仅在用户选择退出时关闭后台工作并销毁主窗口。 */
static LRESULT handle_close(HWND window)
{
    if (pf_ui_close_ask() != PF_UI_CLOSE_QUIT)
        return 0;

    pf_ui_shutdown();
    DestroyWindow(window);
    return 0;
}

/* 功能：主界面窗口过程，分派创建/销毁、定时刷新、键鼠输入、托盘及后台通知消息。 */
LRESULT CALLBACK pf_ui_window_proc(HWND window, UINT message, WPARAM wparam,
                                   LPARAM lparam)
{
    switch (message) {
    case WM_COMMAND:
        if (LOWORD(wparam)>=8100 && LOWORD(wparam)<=8110 && HIWORD(wparam)==BN_CLICKED) {
            if (LOWORD(wparam)==8100) ui_connect_session(2);
            else pf_ui_sftp_command(LOWORD(wparam));
            return 0;
        }
        break;
    case WM_NOTIFY: {
        NMHDR *hdr=(NMHDR *)lparam;
        if(hdr->idFrom==8107 && hdr->code==NM_DBLCLK) { pf_ui_sftp_activate(); return 0; }
        break;
    }
    case WM_CREATE:
        g_window = window;
        if (pf_theme_init(window) != 0)
            return -1;
        if (create_panes(window) != 0)
            return -1;
        layout_window();
        g_taskbar_msg = RegisterWindowMessageW(L"TaskbarCreated");
        if (pf_tray_init(window) != 0)
            pf_log_write(PF_LOG_WARN, "无法创建托盘图标");
        SetTimer(window, PF_UI_TIMER_POLL, 100, NULL);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        ui_terminal_clear_selection();
        menu_hide();
        host_popup_hide();
        toast_hide();
        g_row_hover = -1;
        layout_window();
        if (g_rule_tab == 2)
            terminal_schedule_resize();
        InvalidateRect(window, NULL, FALSE);
        if (wparam == SIZE_MINIMIZED && g_snap.start_minimized) {
            ShowWindow(shell_window(), SW_HIDE);
            pf_tray_balloon(L"端口转发系统",
                            L"已最小化到托盘，转发继续运行。");
        }
        return 0;
    case WM_MOVE:
        menu_hide();
        host_popup_hide();
        toast_hide();
        return 0;
    case WM_TIMER:
        if (wparam == PF_UI_TIMER_POLL) {
            ui_poll();
            pf_ui_sftp_poll();
            if (g_term_resize_pending && GetTickCount64() >= g_term_resize_at) {
                g_term_resize_pending = 0;
                pf_app_shell_resize(g_term_cols, g_term_rows);
            }
        }
        return 0;
    case WM_SETFOCUS:
        field_reset_blink();
        ui_invalidate(&g_layout.session_details);
        return 0;
    case WM_KILLFOCUS:
        menu_hide();
        host_popup_hide();
        g_caret_on = 0;
        g_field_high_surrogate = 0;
        g_field_drag = FIELD_NONE;
        ui_invalidate(&g_layout.session_details);
        InvalidateRect(window, &g_layout.rail_card1, FALSE);
        InvalidateRect(window, &g_layout.rules_body, FALSE);
        return 0;
    case WM_MOUSEMOVE: {
        int x = GET_X_LPARAM(lparam);
        int y = GET_Y_LPARAM(lparam);
        int index = -1;
        pf_hit_id id = hit_find_ex(x, y, &index);
        TRACKMOUSEEVENT track;

        if (g_session_scroll_drag && (wparam & MK_LBUTTON)) {
            int travel = (g_session_scroll_track.bottom - g_session_scroll_track.top) -
                         (g_session_scroll_thumb.bottom - g_session_scroll_thumb.top);
            int position = clamp_int(y - g_session_scroll_grab -
                                     g_session_scroll_track.top, 0, max(0, travel));
            if (travel > 0)
                g_session_scroll = (int)((long long)position * g_session_scroll_max / travel);
            ui_invalidate(&g_layout.session_details);
            return 0;
        }
        if (g_term_scroll_drag && (wparam & MK_LBUTTON)) {
            int travel = (g_term_scroll_track.bottom - g_term_scroll_track.top) -
                         (g_term_scroll_thumb.bottom - g_term_scroll_thumb.top);
            int position = y - g_term_scroll_grab - g_term_scroll_track.top;
            int history = g_terminal ? pf_terminal_scrollback_count(g_terminal) : 0;
            if (position < 0) position = 0;
            if (position > travel) position = travel;
            if (travel > 0)
                ui_terminal_scroll_to(history - (int)((long long)position * history / travel));
            return 0;
        }
        if (g_rule_scroll_drag && (wparam & MK_LBUTTON)) {
            int travel = (g_rule_scroll_track.bottom - g_rule_scroll_track.top) -
                         (g_rule_scroll_thumb.bottom - g_rule_scroll_thumb.top);
            int position = y - g_rule_scroll_grab - g_rule_scroll_track.top;
            int maximum = rule_filtered_count() - g_rule_visible;
            if (position < 0) position = 0;
            if (position > travel) position = travel;
            if (travel > 0 && maximum > 0)
                g_rule_scroll = (int)((long long)position * maximum / travel);
            g_row_hover = -1;
            InvalidateRect(window, &g_layout.rules_body, FALSE);
            return 0;
        }
        if (g_socks_scroll_drag && (wparam & MK_LBUTTON)) {
            int travel = (g_socks_scroll_track.bottom - g_socks_scroll_track.top) -
                         (g_socks_scroll_thumb.bottom - g_socks_scroll_thumb.top);
            int position = y - g_socks_scroll_grab - g_socks_scroll_track.top;
            if (position < 0) position = 0;
            if (position > travel) position = travel;
            if (travel > 0)
                g_socks_scroll = (int)((long long)position *
                                       g_socks_scroll_max / travel);
            InvalidateRect(window, &g_layout.rules, FALSE);
            return 0;
        }
        if (g_term_selecting && (wparam & MK_LBUTTON)) {
            ui_terminal_selection_point(x, y, &g_term_end_row, &g_term_end_col);
            g_term_selected = 1;
            InvalidateRect(window, &g_layout.rules_body, FALSE);
            return 0;
        }
        if (g_field_drag && (wparam & MK_LBUTTON)) {
            field_click(g_field_drag, x, 1);
            return 0;
        }
        {
            int row = (g_rule_tab < 2 &&
                       PtInRect(&g_layout.rules_body, (POINT){x, y}))
                          ? rule_row_at(y) : -1;

            if (row != g_row_hover) {
                g_row_hover = row;
                InvalidateRect(window, &g_layout.rules_body, FALSE);
            }
        }
        if (id != g_hover || index != g_hover_index) {
            pf_hit_id previous = g_hover;

            g_hover = id;
            g_hover_index = index;
            hover_invalidate(previous);
            hover_invalidate(id);
        }
        track.cbSize = sizeof(track);
        track.dwFlags = TME_LEAVE;
        track.hwndTrack = window;
        track.dwHoverTime = 0;
        TrackMouseEvent(&track);
        return 0;
    }
    case WM_MOUSELEAVE:
        if (g_row_hover != -1) {
            g_row_hover = -1;
            InvalidateRect(window, &g_layout.rules_body, FALSE);
        }
        if (g_hover != HIT_NONE || g_hover_index != -1) {
            int was_console = hit_in_console(g_hover);

            g_hover = HIT_NONE;
            g_hover_index = -1;
            if (was_console)
                InvalidateRect(window, &g_layout.console, FALSE);
            InvalidateRect(window, &g_layout.rail_card1, FALSE);
            InvalidateRect(window, &g_layout.rules, FALSE);
            InvalidateRect(window, &g_layout.hero, FALSE);
            InvalidateRect(window, &g_layout.page_tabs, FALSE);
        }
        return 0;
    case WM_MOUSEWHEEL: {
        POINT pt;
        int delta;
        int count;
        int max_scroll;

        pt.x = GET_X_LPARAM(lparam);
        pt.y = GET_Y_LPARAM(lparam);
        ScreenToClient(window, &pt);
        if (PtInRect(&g_layout.session_details, pt)) {
            if (g_session_scroll_max > 0) {
                g_session_wheel_remainder += GET_WHEEL_DELTA_WPARAM(wparam);
                delta = g_session_wheel_remainder / WHEEL_DELTA;
                g_session_wheel_remainder %= WHEEL_DELTA;
                g_session_scroll = clamp_int(g_session_scroll - delta * pf_ui_px(36),
                                             0, g_session_scroll_max);
                ui_invalidate(&g_layout.session_details);
            }
            return 0;
        }
        if (g_rule_tab == 5) {
            if (!PtInRect(&g_layout.console_body, pt))
                break;
            delta = GET_WHEEL_DELTA_WPARAM(wparam) / WHEEL_DELTA;
            g_log_offset -= delta * 3;
            if (g_log_offset < 0)
                g_log_offset = 0;
            g_log_autoscroll = g_log_offset == 0;
            InvalidateRect(window, &g_layout.console_body, FALSE);
            return 0;
        }
        if (g_rule_tab == 4 &&
            (PtInRect(&g_socks_scroll_view, pt) || PtInRect(&g_socks_scroll_track, pt))) {
            if (g_socks_scroll_max <= 0)
                return 0;
            g_socks_wheel_remainder += GET_WHEEL_DELTA_WPARAM(wparam);
            delta = g_socks_wheel_remainder / WHEEL_DELTA;
            g_socks_wheel_remainder %= WHEEL_DELTA;
            g_socks_scroll -= delta * pf_ui_px(36);
            g_socks_scroll = clamp_int(g_socks_scroll, 0,
                                       g_socks_scroll_max);
            InvalidateRect(window, &g_layout.rules, FALSE);
            return 0;
        }
        if (!PtInRect(&g_layout.rules_body, pt)) break;
        if (g_rule_tab == 2) {
            max_scroll = g_terminal != NULL
                             ? pf_terminal_scrollback_count(g_terminal) : 0;
            delta = GET_WHEEL_DELTA_WPARAM(wparam) / WHEEL_DELTA;
            /* Offset is measured backwards from the live screen: wheel up
               increases history offset, wheel down returns toward live output. */
            g_term_scroll += delta * 3;
            if (g_term_scroll < 0) g_term_scroll = 0;
            if (g_term_scroll > max_scroll) g_term_scroll = max_scroll;
            InvalidateRect(window, &g_layout.rules_body, FALSE);
            return 0;
        }
        count = rule_filtered_count();
        max_scroll = count - g_rule_visible;
        if (max_scroll <= 0)
            return 0;
        delta = GET_WHEEL_DELTA_WPARAM(wparam) / WHEEL_DELTA;
        g_rule_scroll -= delta * 3;
        if (g_rule_scroll < 0)
            g_rule_scroll = 0;
        if (g_rule_scroll > max_scroll)
            g_rule_scroll = max_scroll;
        g_row_hover = -1;
        InvalidateRect(window, &g_layout.rules_body, FALSE);
        return 0;
    }
    case WM_RBUTTONUP: {
        POINT screen;
        int row;
        int field = hit_to_field(hit_find(GET_X_LPARAM(lparam),
                                         GET_Y_LPARAM(lparam)));

        GetCursorPos(&screen);
        if (g_rule_tab == 2 && hit_find(GET_X_LPARAM(lparam),
                                       GET_Y_LPARAM(lparam)) == HIT_TERM_CMD) {
            HMENU menu = CreatePopupMenu();
            if (menu) {
                AppendMenuW(menu, MF_STRING | (g_term_selected ? 0 : MF_GRAYED),
                            1, L"复制选区	Ctrl+Shift+C");
                AppendMenuW(menu, MF_STRING | (g_snap.terminal_ready &&
                            IsClipboardFormatAvailable(CF_UNICODETEXT) ? 0 : MF_GRAYED),
                            2, L"粘贴	Ctrl+Shift+V");
                g_terminal_focus = 1;
                g_focus = FIELD_NONE;
                SetFocus(window);
                UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY |
                    TPM_RIGHTBUTTON, screen.x, screen.y, 0, window, NULL);
                DestroyMenu(menu);
                if (command == 1) ui_terminal_copy_selected();
                else if (command == 2) ui_terminal_paste_clipboard();
            }
            return 0;
        }
        if (field != FIELD_NONE) {
            HMENU menu = CreatePopupMenu();
            if (menu != NULL) {
                const wchar_t *text = field_text(field);
                UINT command;
                AppendMenuW(menu, MF_STRING | ((text && text[0]) ? 0 : MF_GRAYED),
                            1, L"复制	Ctrl+C");
                AppendMenuW(menu, MF_STRING | (IsClipboardFormatAvailable(CF_UNICODETEXT) ? 0 : MF_GRAYED),
                            2, L"粘贴	Ctrl+V");
                AppendMenuW(menu, MF_STRING, 3, L"全选	Ctrl+A");
                AppendMenuW(menu, MF_STRING | ((text && text[0]) ? 0 : MF_GRAYED),
                            4, L"剪切	Ctrl+X");
                g_focus = field;
                g_terminal_focus = 0;
                SetFocus(window);
                field_reset_blink();
                command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY |
                                   TPM_RIGHTBUTTON, screen.x, screen.y,
                                   0, window, NULL);
                if (command == 1) ui_copy_field(field);
                else if (command == 2) ui_paste_field(field);
                else if (command == 3) ui_select_all(field);
                else if (command == 4) ui_cut_field(field);
                field_reset_blink();
                DestroyMenu(menu);
            }
            return 0;
        }
        POINT client_point = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        if (g_rule_tab > 1 || !PtInRect(&g_layout.rules_body, client_point))
            return 0;
        row = rule_row_at(GET_Y_LPARAM(lparam));
        if (row >= 0)
            menu_open(row, screen.x, screen.y);
        return 0;
    }
    case WM_CAPTURECHANGED:
        /* Capture can be lost outside any thumb; always end every drag. */
        g_term_scroll_drag = 0;
        g_rule_scroll_drag = 0;
        g_socks_scroll_drag = 0;
        g_session_scroll_drag = 0;
        ui_invalidate(&g_layout.session_details);
        g_term_selecting = 0;
        g_field_drag = FIELD_NONE;
        return 0;
    case WM_LBUTTONDOWN:
        ui_mouse_down(GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
        return 0;
    case WM_LBUTTONUP:
        ui_mouse_up(GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lparam) == HTCLIENT) {
            POINT pt;
            pf_hit_id hover_id;

            GetCursorPos(&pt);
            ScreenToClient(window, &pt);
            hover_id = hit_find(pt.x, pt.y);
            if (hit_is_field(hover_id) || hover_id == HIT_TERM_CMD ||
                socks_field_from_hit(hover_id) != SOCKS_FIELD_NONE) {
                SetCursor(LoadCursorW(NULL, IDC_IBEAM));
                return TRUE;
            }
        }
        return DefWindowProcW(window, message, wparam, lparam);
    case PF_WM_APP_TERM_RAW: {
        pf_app_snapshot current;
        pf_app_get_snapshot(&current);
        pf_term_packet *packet = (pf_term_packet *)lparam;
        if (packet != NULL && packet->generation == current.terminal_generation) {
            ui_terminal_ensure();
            if (g_terminal != NULL) {
                ui_terminal_clear_selection();
                pf_terminal_feed(g_terminal, packet->bytes, packet->length);
                InvalidateRect(window, &g_layout.rules_body, FALSE);
            }
        }
        free(packet);
        return 0;
    }
    case WM_CHAR:
        if (g_rule_tab == 4 && g_socks_focus != SOCKS_FIELD_NONE) {
            socks_edit_char((wchar_t)wparam);
            return 0;
        }
        if (g_terminal_focus) {
            /* TranslateMessage can produce uppercase C/V for Ctrl+Shift shortcuts. */
            if ((GetKeyState(VK_CONTROL) & 0x8000) &&
                (GetKeyState(VK_SHIFT) & 0x8000) &&
                (wparam == 'C' || wparam == 'c' || wparam == 'V' || wparam == 'v' ||
                 wparam == 3 || wparam == 22)) return 0;
            if (wparam >= 0xD800 && wparam <= 0xDBFF) {
                g_term_high_surrogate = (WCHAR)wparam;
                return 0;
            }
            {
                uint32_t cp = (uint32_t)wparam;
                if (wparam >= 0xDC00 && wparam <= 0xDFFF &&
                    g_term_high_surrogate != 0) {
                    cp = 0x10000u +
                         (((uint32_t)g_term_high_surrogate - 0xD800u) << 10) +
                         ((uint32_t)wparam - 0xDC00u);
                    g_term_high_surrogate = 0;
                }
                if (cp >= 0xD800 && cp <= 0xDFFF)
                    return 0;
                if (cp < 0x20)
                    return 0;
                ui_terminal_ensure();
                if (g_terminal != NULL) {
                    ui_terminal_follow_input();
                    pf_terminal_text(g_terminal, cp, VTERM_MOD_NONE);
                }
            }
            return 0;
        }
        if (g_focus != FIELD_NONE) {
            host_popup_hide();
            ui_edit_char((wchar_t)wparam);
            return 0;
        }
        return DefWindowProcW(window, message, wparam, lparam);
    case WM_KEYDOWN:
        if (g_session_focus) {
            int step = max(pf_ui_px(16),
                           g_session_view.bottom - g_session_view.top - pf_ui_px(16));
            switch (wparam) {
            case VK_UP: g_session_scroll -= pf_ui_px(16); break;
            case VK_DOWN: g_session_scroll += pf_ui_px(16); break;
            case VK_PRIOR: g_session_scroll -= step; break;
            case VK_NEXT: g_session_scroll += step; break;
            case VK_HOME: g_session_scroll = 0; break;
            case VK_END: g_session_scroll = g_session_scroll_max; break;
            case VK_TAB:
            case VK_ESCAPE:
                g_session_focus = 0;
                ui_focus_move(1);
                break;
            default:
                return 0;
            }
            g_session_scroll = clamp_int(g_session_scroll, 0, g_session_scroll_max);
            ui_invalidate(&g_layout.session_details);
            return 0;
        }
        if (g_host_popup != NULL && IsWindowVisible(g_host_popup)) {
            if (wparam == VK_ESCAPE) {
                host_popup_hide();
                return 0;
            }
            if (wparam == VK_RETURN) {
                if (g_host_popup_hover >= 0)
                    host_popup_activate(g_host_popup_hover);
                else
                    host_popup_hide();
                return 0;
            }
            if (wparam == VK_DOWN || wparam == VK_UP) {
                host_popup_step(wparam == VK_DOWN ? 1 : -1);
                return 0;
            }
        }
        if (g_rule_tab == 4 && g_socks_focus == SOCKS_FIELD_NONE &&
            g_focus == FIELD_NONE &&
            (wparam == VK_UP || wparam == VK_DOWN ||
             wparam == VK_PRIOR || wparam == VK_NEXT)) {
            int step = wparam == VK_PRIOR || wparam == VK_NEXT
                           ? g_socks_scroll_view.bottom - g_socks_scroll_view.top
                           : pf_ui_px(36);
            g_socks_scroll += (wparam == VK_UP || wparam == VK_PRIOR)
                                  ? -step : step;
            g_socks_scroll = clamp_int(g_socks_scroll, 0,
                                       g_socks_scroll_max);
            InvalidateRect(window, &g_layout.rules, FALSE);
            return 0;
        }
        if (g_rule_tab < 2 && g_focus == FIELD_NONE &&
            (wparam == VK_UP || wparam == VK_DOWN ||
             wparam == VK_PRIOR || wparam == VK_NEXT)) {
            int max_scroll = rule_filtered_count() - g_rule_visible;
            int step = wparam == VK_PRIOR || wparam == VK_NEXT
                           ? g_rule_visible - 1 : 1;
            if (step < 1) step = 1;
            g_rule_scroll += (wparam == VK_UP || wparam == VK_PRIOR)
                                 ? -step : step;
            g_rule_scroll = clamp_int(g_rule_scroll, 0,
                                      max_scroll > 0 ? max_scroll : 0);
            InvalidateRect(window, &g_layout.rules_body, FALSE);
            return 0;
        }
        if (g_rule_tab == 4 && g_socks_focus != SOCKS_FIELD_NONE) {
            int shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;

            if ((GetKeyState(VK_CONTROL) & 0x8000) && wparam == 'V') {
                socks_paste();
                return 0;
            }
            switch (wparam) {
            case VK_BACK:
                socks_edit_backspace();
                return 0;
            case VK_TAB:
                socks_focus_step(shift ? -1 : 1);
                return 0;
            case VK_ESCAPE:
                socks_focus_field(SOCKS_FIELD_NONE);
                return 0;
            case VK_RETURN:
                socks_page_apply();
                return 0;
            default:
                return DefWindowProcW(window, message, wparam, lparam);
            }
        }
        if (g_terminal_focus) {
            int shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            int ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if (shift && ctrl && wparam == VK_END) {
                ui_terminal_scroll_to(0);
                return 0;
            }
            if (shift && !ctrl && (wparam == VK_PRIOR || wparam == VK_NEXT)) {
                int page = g_term_visible > 1 ? g_term_visible - 1 : 1;
                ui_terminal_scroll_to(g_term_scroll + (wparam == VK_PRIOR ? page : -page));
                return 0;
            }
            if ((GetKeyState(VK_CONTROL) & 0x8000) &&
                (GetKeyState(VK_SHIFT) & 0x8000)) {
                if (wparam == 'C') { ui_terminal_copy_selected(); return 0; }
                if (wparam == 'V') { ui_terminal_paste_clipboard(); return 0; }
            }
            if ((GetKeyState(VK_CONTROL) & 0x8000) && wparam == 'C') {
                ui_terminal_follow_input();
                pf_app_shell_interrupt();
                return 0;
            }
            if (wparam == VK_TAB) {
                ui_terminal_send_key(wparam);
                return 0;
            }
            if (wparam == VK_ESCAPE) {
                ui_terminal_send_key(wparam);
                return 0;
            }
            ui_terminal_send_key(wparam);
            if (wparam >= VK_F1 && wparam <= VK_F12)
                return DefWindowProcW(window, message, wparam, lparam);
            return 0;
        }
        if (g_focus == FIELD_HOST && wparam == VK_F4) {
            host_popup_toggle();
            return 0;
        }
        if (g_focus != FIELD_NONE && (GetKeyState(VK_CONTROL) & 0x8000)) {
            switch (wparam) {
            case 'C': ui_copy_field(g_focus); return 0;
            case 'V': ui_paste_field(g_focus); return 0;
            case 'X': ui_cut_field(g_focus); return 0;
            case 'A': ui_select_all(g_focus); return 0;
            default: break;
            }
        }
        switch (wparam) {
        case VK_TAB:
            ui_focus_move((GetKeyState(VK_SHIFT) & 0x8000) ? -1 : 1);
            return 0;
        case VK_ESCAPE:
            if (g_terminal_focus) {
                ui_terminal_send_key(VK_ESCAPE);
            } else if (g_focus != FIELD_NONE) {
                g_focus = FIELD_NONE;
                g_kb_focus = HIT_NONE;
                g_kb_focus_index = -1;
                g_kb_cues = 0;
                InvalidateRect(window, &g_layout.rail_card1, FALSE);
            } else if (g_kb_focus != HIT_NONE) {
                kb_invalidate_hit(g_kb_focus, g_kb_focus_index);
                g_kb_focus = HIT_NONE;
                g_kb_focus_index = -1;
                g_kb_cues = 0;
            }
            return 0;
        case VK_RETURN:
            if (g_terminal_focus) {
                ui_terminal_send_key(VK_RETURN);
                return 0;
            }
            ui_kb_activate();
            return 0;
        case VK_SPACE:
            if (kb_focus_visible()) {
                ui_kb_activate();
                return 0;
            }
            break;
        case VK_UP:
        case VK_DOWN:
        case VK_BACK:
        case VK_DELETE:
        case VK_LEFT:
        case VK_RIGHT:
        case VK_HOME:
        case VK_END:
            if (g_terminal_focus) {
                ui_terminal_send_key(wparam);
                return 0;
            }
            if (g_focus != FIELD_NONE &&
                (wparam == VK_BACK || wparam == VK_DELETE ||
                 wparam == VK_LEFT || wparam == VK_RIGHT ||
                 wparam == VK_HOME || wparam == VK_END)) {
                ui_edit_key((int)wparam);
                return 0;
            }
            break;
        default:
            break;
        }
        return DefWindowProcW(window, message, wparam, lparam);
    case WM_PAINT: {
        PAINTSTRUCT ps;
        RECT update;
        int has_update;

        /* Every pixel is owned by a pane, so the update region is handed over
           to them and the shell window itself draws nothing. The region is
           read before BeginPaint, because the paint clip is already empty
           where the child panes cover the window. */
        has_update = GetUpdateRect(window, &update, FALSE);
        BeginPaint(window, &ps);
        if (has_update && !IsRectEmpty(&update))
            ui_invalidate(&update);
        EndPaint(window, &ps);
        return 0;
    }
    case WM_DPICHANGED: {
        RECT *suggested = (RECT *)lparam;

        pf_ui_apply_dpi(HIWORD(wparam));
        SetWindowPos(window, NULL, suggested->left, suggested->top,
                     suggested->right - suggested->left,
                     suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_GETMINMAXINFO: {
        MINMAXINFO *info = (MINMAXINFO *)lparam;

        pf_ui_min_track_size(window, &info->ptMinTrackSize);
        return 0;
    }
    case PF_WM_APP_LOG:
        log_append((int)wparam, (const wchar_t *)lparam);
        return 0;
    case PF_WM_APP_TERM:
        {
            pf_app_snapshot current;
            pf_app_get_snapshot(&current);
            if ((unsigned)(wparam >> 8) == current.terminal_generation)
                term_append((int)(wparam & 255), (const wchar_t *)lparam);
        }
        free((wchar_t *)lparam);
        return 0;
    case PF_WM_APP_RESTORE:
        if (IsIconic(shell_window()))
            ShowWindow(shell_window(), SW_RESTORE);
        SetForegroundWindow(shell_window());
        return 0;
    case PF_WM_TRAY_EVENT:
        pf_tray_handle(wparam, lparam);
        return 0;
    case PF_WM_TRAY_TOGGLE:
        if (IsWindowVisible(shell_window()) && !IsIconic(shell_window())) {
            ShowWindow(shell_window(), SW_HIDE);
        } else {
            ShowWindow(shell_window(), SW_SHOW);
            ShowWindow(shell_window(), SW_RESTORE);
            SetForegroundWindow(shell_window());
        }
        return 0;
    case PF_WM_TRAY_CONNECT:
        ui_primary_action();
        InvalidateRect(window, NULL, FALSE);
        return 0;
    case PF_WM_TRAY_RULES_START:
        ui_rule_set_all(1);
        InvalidateRect(window, NULL, FALSE);
        return 0;
    case PF_WM_TRAY_RULES_STOP:
        ui_rule_set_all(0);
        InvalidateRect(window, NULL, FALSE);
        return 0;
    case PF_WM_TRAY_EXIT:
        PostMessageW(window, WM_CLOSE, 0, 0);
        return 0;
    case WM_QUERYENDSESSION:
        ui_save_settings();
        pf_log_write(PF_LOG_INFO, "系统即将结束会话，已保存当前配置");
        return TRUE;
    case WM_CLOSE: {
        /* Hosted in the MFC frame: the frame owns the top-level window, so its
           own close handling must run (tray commands post WM_CLOSE here). */
        HWND root = GetAncestor(window, GA_ROOT);

        if (root != NULL && root != window) {
            PostMessageW(root, WM_CLOSE, 0, 0);
            return 0;
        }
        return handle_close(window);
    }
    case WM_DESTROY:
        KillTimer(window, PF_UI_TIMER_POLL);
        for (int pane = 0; pane < PF_PANE_COUNT; pane++)
            g_panes[pane] = NULL;
        pf_tray_shutdown();
        free_log();
        free_term();
        if (g_term_font != NULL) {
            DeleteObject(g_term_font);
            g_term_font = NULL;
        }
        pf_theme_shutdown();
        PostQuitMessage(0);
        return 0;
    default:
        if (g_taskbar_msg != 0 && message == g_taskbar_msg) {
            pf_tray_rebuild();
            return 0;
        }
        return DefWindowProcW(window, message, wparam, lparam);
    }
    return 0;
}
