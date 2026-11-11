/*
 * SSH connectivity tester (M3 acceptance aid).
 *
 * The user types host/port/user/password into the window; nothing is written
 * to disk except the TOFU host key in the normal known_hosts file. The
 * password lives only in the edit control and in libssh's zeroed copy.
 *
 * The optional checkbox registers an ephemeral remote forward on
 * 127.0.0.1 so the test also proves that tcpip-forward works against the
 * server; it forwards to an unused local port and carries no data.
 */
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include <winsock2.h>
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "forward.h"
#include "log.h"
#include "util.h"

#define WM_APP_LOG (WM_APP + 1)

#define ID_HOST       1001
#define ID_PORT       1002
#define ID_USER       1003
#define ID_PASSWORD   1004
#define ID_SHOW       1005
#define ID_FORWARD    1006
#define ID_TEST       1007
#define ID_STOP       1008
#define ID_CLEAR      1009
#define ID_LOG        1010
#define ID_STATUS     1011
#define ID_KNOWN      1012
#define ID_REMOTE     1013
#define ID_LOCAL      1014
#define ID_PUBLIC     1015
#define ID_SOCKS      1016
#define ID_SOCKS_PORT 1017

static HWND g_window;
static HWND g_host, g_port, g_user, g_password, g_show, g_forward;
static HWND g_remote, g_local, g_public, g_socks, g_socks_port;
static HWND g_test, g_stop, g_clear, g_status, g_log, g_known;
static HFONT g_font;
static pf_forward_manager *g_manager;
static pf_ssh_state g_last_state;
static unsigned g_last_bound;
static wchar_t g_known_hosts[1024];
/* Snapshot of what the running session was started with. */
static int g_run_forward, g_run_socks;
static unsigned short g_run_local;
static const char *g_run_bind = "127.0.0.1";
static int g_dpi = 96;
static volatile LONG g_closing;

static int S(int value)
{
    return MulDiv(value, g_dpi, 96);
}

static const wchar_t *state_name(pf_ssh_state state)
{
    switch (state) {
    case PF_SSH_IDLE:           return L"空闲";
    case PF_SSH_CONNECTING:     return L"正在连接";
    case PF_SSH_AUTHENTICATING: return L"正在认证";
    case PF_SSH_READY:          return L"已连接";
    case PF_SSH_RETRYING:       return L"连接中断，正在重试";
    case PF_SSH_FATAL:          return L"连接失败";
    case PF_SSH_STOPPED:        return L"已停止";
    default:                    return L"未知状态";
    }
}

static void log_append(const wchar_t *text)
{
    int length;

    if (g_log == NULL || text == NULL)
        return;
    length = GetWindowTextLengthW(g_log);
    if (length > 200000) {
        SetWindowTextW(g_log, L"");
        log_append(L"（日志过长，已清空）\r\n");
        length = 0;
    }
    /* EM_REPLACESEL is ignored on a read-only edit; WM_SETTEXT is not, but
       rebuilding the whole buffer per line would be quadratic. */
    SendMessageW(g_log, EM_SETREADONLY, FALSE, 0);
    SendMessageW(g_log, EM_SETSEL, (WPARAM)length, (LPARAM)length);
    SendMessageW(g_log, EM_REPLACESEL, FALSE, (LPARAM)text);
    SendMessageW(g_log, EM_REPLACESEL, FALSE, (LPARAM)L"\r\n");
    SendMessageW(g_log, EM_SCROLLCARET, 0, 0);
    SendMessageW(g_log, EM_SETREADONLY, TRUE, 0);
}

static void log_printf(const wchar_t *fmt, ...)
{
    wchar_t buffer[2048];
    va_list ap;

    va_start(ap, fmt);
    _vsnwprintf(buffer, 2048, fmt, ap);
    va_end(ap);
    buffer[2047] = L'\0';
    log_append(buffer);
}

/* Called on the SSH thread. Only PostMessageW is safe here. */
static void ui_log_sink(pf_log_level level, const char *line, void *ctx)
{
    wchar_t *copy;

    (void)level;
    (void)ctx;
    if (g_closing)
        return;
    copy = pf_utf8_to_wide_dup(line);
    if (copy == NULL)
        return;
    if (!PostMessageW(g_window, WM_APP_LOG, 0, (LPARAM)copy))
        free(copy);
}

static wchar_t *edit_text(HWND edit)
{
    wchar_t *buffer = calloc(1024, sizeof(wchar_t));

    if (buffer == NULL)
        return NULL;
    GetWindowTextW(edit, buffer, 1024);
    return buffer;
}

static void set_running(int running)
{
    EnableWindow(g_test, !running);
    EnableWindow(g_stop, running);
    EnableWindow(g_host, !running);
    EnableWindow(g_port, !running);
    EnableWindow(g_user, !running);
    EnableWindow(g_password, !running);
    EnableWindow(g_forward, !running);
    EnableWindow(g_remote, !running);
    EnableWindow(g_local, !running);
    EnableWindow(g_public, !running);
    EnableWindow(g_socks, !running);
    EnableWindow(g_socks_port, !running);
}

/* Reads a port field. Returns -1 when empty or outside min..65535. */
static long read_port(HWND edit, unsigned long min)
{
    wchar_t text[16];
    wchar_t *end = NULL;
    unsigned long value;

    GetWindowTextW(edit, text, 16);
    if (text[0] == L'\0')
        return -1;
    value = wcstoul(text, &end, 10);
    if (end == NULL || *end != L'\0' || value < min || value > 65535)
        return -1;
    return (long)value;
}

static int is_checked(HWND button)
{
    return SendMessageW(button, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

static void stop_manager(const wchar_t *reason)
{
    if (g_manager == NULL)
        return;
    pf_forward_stop(g_manager);
    g_manager = NULL;
    g_last_bound = 0;
    set_running(0);
    SetWindowTextW(g_status, L"状态：已停止");
    if (reason != NULL)
        log_printf(L"[状态] %ls", reason);
}

static void start_test(void)
{
    wchar_t host_w[256], user_w[128], port_w[16], *password_w;
    char *host = NULL, *user = NULL, *password = NULL;
    pf_ssh_options options;
    pf_rule rules[2];
    unsigned count = 0;
    long remote_port = 0, local_port = 0, socks_port = 0;
    int want_forward, want_socks, want_public;
    unsigned long port_value;
    unsigned short port;
    wchar_t status[512];

    if (g_manager != NULL)
        return;
    GetWindowTextW(g_host, host_w, 256);
    GetWindowTextW(g_port, port_w, 16);
    GetWindowTextW(g_user, user_w, 128);
    password_w = edit_text(g_password);
    port_value = wcstoul(port_w, NULL, 10);
    port = (unsigned short)port_value;

    if (host_w[0] == L'\0' || user_w[0] == L'\0') {
        MessageBoxW(g_window, L"请填写主机和用户名。",
                    L"SSH 连通性测试", MB_OK | MB_ICONINFORMATION);
        free(password_w);
        return;
    }
    if (port_value == 0 || port_value > 65535) {
        MessageBoxW(g_window, L"端口必须在 1 到 65535 之间。",
                    L"SSH 连通性测试", MB_OK | MB_ICONINFORMATION);
        free(password_w);
        return;
    }
    if (password_w == NULL || password_w[0] == L'\0') {
        MessageBoxW(g_window, L"请填写密码。当前测试工具只支持密码认证。",
                    L"SSH 连通性测试", MB_OK | MB_ICONINFORMATION);
        free(password_w);
        return;
    }
    want_forward = is_checked(g_forward);
    want_public = is_checked(g_public);
    want_socks = is_checked(g_socks);
    if (want_forward) {
        remote_port = read_port(g_remote, 0);
        local_port = read_port(g_local, 1);
        if (remote_port < 0 || local_port < 0) {
            MessageBoxW(g_window,
                        L"远程端口须为 0–65535（0 表示由服务器分配），"
                        L"本地端口须为 1–65535。",
                        L"SSH 连通性测试", MB_OK | MB_ICONINFORMATION);
            free(password_w);
            return;
        }
    }
    if (want_socks) {
        socks_port = read_port(g_socks_port, 1);
        if (socks_port < 0) {
            MessageBoxW(g_window, L"代理端口须为 1–65535。",
                        L"SSH 连通性测试", MB_OK | MB_ICONINFORMATION);
            free(password_w);
            return;
        }
    }

    host = pf_wide_to_utf8_dup(host_w);
    user = pf_wide_to_utf8_dup(user_w);
    password = pf_wide_to_utf8_dup(password_w);
    SecureZeroMemory(password_w, 1024 * sizeof(wchar_t));
    free(password_w);
    if (host == NULL || user == NULL || password == NULL) {
        MessageBoxW(g_window, L"内存不足。", L"SSH 连通性测试",
                    MB_OK | MB_ICONERROR);
        goto done;
    }

    memset(&options, 0, sizeof(options));
    memset(rules, 0, sizeof(rules));
    snprintf(options.host, sizeof(options.host), "%s", host);
    snprintf(options.user, sizeof(options.user), "%s", user);
    options.port = port;
    options.password = password;
    options.connect_timeout_s = 15;
    options.keepalive_ms = 15000;
    wcsncpy(options.known_hosts, g_known_hosts, 1023);
    options.known_hosts[1023] = L'\0';

    SetWindowTextW(g_log, L"");
    log_printf(L"目标：%ls:%u，用户 %ls", host_w, (unsigned)port, user_w);
    log_printf(L"known_hosts：%ls", options.known_hosts[0] ? options.known_hosts
                                                         : L"libssh 默认路径");
    g_run_bind = want_public ? "0.0.0.0" : "127.0.0.1";
    if (want_forward) {
        rules[count].kind = PF_RULE_FORWARD;
        rules[count].remote_port = (unsigned short)remote_port;
        rules[count].local_port = (unsigned short)local_port;
        count++;
        if (remote_port == 0)
            log_printf(L"[转发] 申请远程 %hs:（服务器分配）→ 本机 127.0.0.1:%ld",
                       g_run_bind, local_port);
        else
            log_printf(L"[转发] 申请远程 %hs:%ld → 本机 127.0.0.1:%ld",
                       g_run_bind, remote_port, local_port);
        if (want_public)
            log_append(L"[警告] 远程监听 0.0.0.0：服务器上的任何人都能访问"
                       L"该端口（需要 sshd 开启 GatewayPorts）。");
    }
    if (want_socks) {
        rules[count].kind = PF_RULE_SOCKS;
        rules[count].local_port = (unsigned short)socks_port;
        count++;
    }

    g_last_state = PF_SSH_IDLE;
    g_last_bound = 0;
    g_run_forward = want_forward;
    g_run_socks = want_socks;
    g_run_local = (unsigned short)local_port;
    if (pf_forward_start(&g_manager, &options, rules, count, g_run_bind,
                         "127.0.0.1") != 0) {
        g_manager = NULL;
        if (want_socks) {
            MessageBoxW(g_window,
                        L"无法启动会话。若勾选了 SOCKS5 代理，请确认代理端口"
                        L"未被其他程序占用。",
                        L"SSH 连通性测试", MB_OK | MB_ICONERROR);
        } else {
            MessageBoxW(g_window, L"无法启动 SSH 会话（参数或资源错误）。",
                        L"SSH 连通性测试", MB_OK | MB_ICONERROR);
        }
        log_append(L"[错误] 无法启动 SSH 会话");
        goto done;
    }
    if (want_socks)
        log_printf(L"[代理] SOCKS5 已在 127.0.0.1:%ld 监听（SSH 就绪后可用；"
                   L"仅本机可连，无认证）", socks_port);
    set_running(1);
    swprintf(status, 512, L"状态：%ls", state_name(PF_SSH_IDLE));
    SetWindowTextW(g_status, status);
    log_append(L"[状态] 正在连接…");

done:
    if (password != NULL) {
        SecureZeroMemory(password, strlen(password));
        free(password);
    }
    free(host);
    free(user);
}

static void create_controls(HWND hwnd)
{
    HINSTANCE instance = (HINSTANCE)GetWindowLongPtrW(hwnd, GWLP_HINSTANCE);
    int margin = S(16);
    int label_w = S(64);
    int field_x = margin + label_w;
    int field_w = S(300);
    int right_x = field_x + field_w + S(16);
    int row_h = S(24);
    int y = S(36);
    HWND group;

    group = CreateWindowExW(0, L"BUTTON", L"SSH 服务器",
                            WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                            margin, S(10), S(544), S(160), hwnd, NULL,
                            instance, NULL);
    SendMessageW(group, WM_SETFONT, (WPARAM)g_font, TRUE);

    CreateWindowExW(0, L"STATIC", L"主机", WS_CHILD | WS_VISIBLE | SS_RIGHT,
                    margin + S(4), y + S(4), label_w - S(8), row_h, hwnd,
                    NULL, instance, NULL);
    g_host = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                             field_x, y, field_w, row_h, hwnd,
                             (HMENU)ID_HOST, instance, NULL);

    CreateWindowExW(0, L"STATIC", L"端口", WS_CHILD | WS_VISIBLE | SS_RIGHT,
                    right_x - S(48), y + S(4), S(40), row_h, hwnd, NULL,
                    instance, NULL);
    g_port = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"22",
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER |
                                 ES_AUTOHSCROLL,
                             right_x, y, S(72), row_h, hwnd,
                             (HMENU)ID_PORT, instance, NULL);

    y += S(34);
    CreateWindowExW(0, L"STATIC", L"用户名", WS_CHILD | WS_VISIBLE | SS_RIGHT,
                    margin + S(4), y + S(4), label_w - S(8), row_h, hwnd,
                    NULL, instance, NULL);
    g_user = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                             field_x, y, field_w, row_h, hwnd,
                             (HMENU)ID_USER, instance, NULL);
    g_show = CreateWindowExW(0, L"BUTTON", L"显示密码",
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                             right_x, y + S(2), S(120), row_h, hwnd,
                             (HMENU)ID_SHOW, instance, NULL);

    y += S(34);
    CreateWindowExW(0, L"STATIC", L"密码", WS_CHILD | WS_VISIBLE | SS_RIGHT,
                    margin + S(4), y + S(4), label_w - S(8), row_h, hwnd,
                    NULL, instance, NULL);
    g_password = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                                     ES_PASSWORD | ES_AUTOHSCROLL,
                                 field_x, y, field_w, row_h, hwnd,
                                 (HMENU)ID_PASSWORD, instance, NULL);

    y += S(34);
    g_known = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE |
                                                    SS_PATHELLIPSIS,
                              field_x, y + S(2), S(460), row_h, hwnd,
                              (HMENU)ID_KNOWN, instance, NULL);

    group = CreateWindowExW(0, L"BUTTON", L"端口转发与代理",
                            WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
                            margin, S(174), S(544), S(92), hwnd, NULL,
                            instance, NULL);
    SendMessageW(group, WM_SETFONT, (WPARAM)g_font, TRUE);

    g_forward = CreateWindowExW(0, L"BUTTON", L"远程转发",
                                WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                                    BS_AUTOCHECKBOX,
                                margin + S(8), S(192), S(96), S(24), hwnd,
                                (HMENU)ID_FORWARD, instance, NULL);
    CreateWindowExW(0, L"STATIC", L"远程端口",
                    WS_CHILD | WS_VISIBLE | SS_RIGHT, margin + S(108),
                    S(196), S(60), S(20), hwnd, NULL, instance, NULL);
    g_remote = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"0",
                               WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER |
                                   ES_AUTOHSCROLL,
                               margin + S(172), S(192), S(64), S(24), hwnd,
                               (HMENU)ID_REMOTE, instance, NULL);
    CreateWindowExW(0, L"STATIC", L"→ 本机",
                    WS_CHILD | WS_VISIBLE | SS_RIGHT, margin + S(240),
                    S(196), S(56), S(20), hwnd, NULL, instance, NULL);
    g_local = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                              WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER |
                                  ES_AUTOHSCROLL,
                              margin + S(300), S(192), S(64), S(24), hwnd,
                              (HMENU)ID_LOCAL, instance, NULL);
    g_public = CreateWindowExW(0, L"BUTTON", L"监听 0.0.0.0",
                               WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                                   BS_AUTOCHECKBOX,
                               margin + S(376), S(194), S(150), S(24), hwnd,
                               (HMENU)ID_PUBLIC, instance, NULL);

    g_socks = CreateWindowExW(0, L"BUTTON", L"SOCKS5 代理",
                              WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                                  BS_AUTOCHECKBOX,
                              margin + S(8), S(224), S(110), S(24), hwnd,
                              (HMENU)ID_SOCKS, instance, NULL);
    CreateWindowExW(0, L"STATIC", L"代理端口",
                    WS_CHILD | WS_VISIBLE | SS_RIGHT, margin + S(122),
                    S(228), S(60), S(20), hwnd, NULL, instance, NULL);
    g_socks_port = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"1080",
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                                       ES_NUMBER | ES_AUTOHSCROLL,
                                   margin + S(188), S(224), S(64), S(24), hwnd,
                                   (HMENU)ID_SOCKS_PORT, instance, NULL);
    CreateWindowExW(0, L"STATIC", L"仅绑定 127.0.0.1，无认证",
                    WS_CHILD | WS_VISIBLE, margin + S(264), S(228), S(240),
                    S(20), hwnd, NULL, instance, NULL);

    g_test = CreateWindowExW(0, L"BUTTON", L"测试连接",
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                                 BS_DEFPUSHBUTTON,
                             margin, S(280), S(120), S(32), hwnd,
                             (HMENU)ID_TEST, instance, NULL);
    g_stop = CreateWindowExW(0, L"BUTTON", L"停止",
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                             margin + S(132), S(280), S(90), S(32), hwnd,
                             (HMENU)ID_STOP, instance, NULL);
    g_clear = CreateWindowExW(0, L"BUTTON", L"清空日志",
                              WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                              margin + S(234), S(280), S(90), S(32), hwnd,
                              (HMENU)ID_CLEAR, instance, NULL);
    g_status = CreateWindowExW(0, L"STATIC", L"状态：未连接",
                               WS_CHILD | WS_VISIBLE,
                               margin, S(322), S(544), S(24), hwnd,
                               (HMENU)ID_STATUS, instance, NULL);
    g_log = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_MULTILINE |
                                ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL,
                            margin, S(350), S(544), S(220), hwnd,
                            (HMENU)ID_LOG, instance, NULL);

    {
        HWND children[] = {group, g_host, g_port, g_user, g_password, g_show,
                           g_known, g_forward, g_remote, g_local, g_public,
                           g_socks, g_socks_port, g_test, g_stop, g_clear,
                           g_status, g_log};
        HWND child = GetWindow(hwnd, GW_CHILD);

        for (unsigned i = 0; i < sizeof(children) / sizeof(children[0]); i++)
            SendMessageW(children[i], WM_SETFONT, (WPARAM)g_font, TRUE);
        while (child != NULL) {
            wchar_t cls[16];
            GetClassNameW(child, cls, 16);
            if (wcscmp(cls, L"Static") == 0 &&
                GetWindowLongPtrW(child, GWL_ID) == 0) {
                SendMessageW(child, WM_SETFONT, (WPARAM)g_font, TRUE);
            }
            child = GetWindow(child, GW_HWNDNEXT);
        }
    }

    EnableWindow(g_stop, FALSE);
    SetFocus(g_host);
}

static void on_timer(void)
{
    char detail[512] = "";

    if (g_manager == NULL)
        return;
    {
        pf_ssh_state state = pf_forward_state(g_manager, detail, sizeof(detail));
        wchar_t wide_detail[512] = L"";
        wchar_t status[768];

        if (detail[0] != '\0')
            pf_utf8_to_wide(detail, wide_detail, 512);
        if (state != g_last_state) {
            if (wide_detail[0] != L'\0')
                log_printf(L"[状态] %ls：%ls", state_name(state), wide_detail);
            else
                log_printf(L"[状态] %ls", state_name(state));
            g_last_state = state;
        }
        if (state == PF_SSH_READY && (g_run_forward || g_run_socks)) {
            wchar_t part[256] = L"";
            int used;

            used = swprintf(status, 768, L"状态：%ls", state_name(state));
            if (g_run_forward) {
                unsigned bound = pf_forward_bound_port(g_manager, 0);

                if (bound != 0 && bound != g_last_bound) {
                    g_last_bound = bound;
                    log_printf(L"[转发] 远程监听已注册：%hs:%u → 127.0.0.1:%u",
                               g_run_bind, bound, (unsigned)g_run_local);
                }
                if (bound != 0)
                    swprintf(part, 256, L"；转发 %hs:%u→本机:%u", g_run_bind,
                             bound, (unsigned)g_run_local);
                else
                    swprintf(part, 256, L"；正在注册远程监听…");
                if (used > 0)
                    used += swprintf(status + used, 768 - used, L"%ls", part);
            }
            if (g_run_socks && used > 0)
                swprintf(status + used, 768 - used, L"；SOCKS5 127.0.0.1:%u",
                         pf_forward_socks_port(g_manager));
        } else if (wide_detail[0] != L'\0') {
            swprintf(status, 768, L"状态：%ls — %ls", state_name(state),
                     wide_detail);
        } else {
            swprintf(status, 768, L"状态：%ls", state_name(state));
        }
        SetWindowTextW(g_status, status);

        if (state == PF_SSH_FATAL || state == PF_SSH_STOPPED) {
            int failed = state == PF_SSH_FATAL;

            stop_manager(NULL);
            SetWindowTextW(g_status,
                           failed ? L"状态：连接失败" : L"状态：已停止");
        }
    }
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam,
                                    LPARAM lparam)
{
    switch (message) {
    case WM_CREATE:
        g_window = hwnd;
        create_controls(hwnd);
        SetTimer(hwnd, 1, 200, NULL);
        return 0;
    case WM_TIMER:
        on_timer();
        return 0;
    case WM_APP_LOG:
        if (lparam != 0) {
            log_append((const wchar_t *)lparam);
            free((void *)lparam);
        }
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wparam)) {
        case ID_TEST:
            start_test();
            return 0;
        case ID_STOP:
            stop_manager(L"已按“停止”结束会话");
            return 0;
        case ID_CLEAR:
            SetWindowTextW(g_log, L"");
            return 0;
        case ID_SHOW:
            SendMessageW(g_password, EM_SETPASSWORDCHAR,
                         SendMessageW(g_show, BM_GETCHECK, 0, 0) == BST_CHECKED
                             ? 0
                             : 0x25CF,
                         0);
            InvalidateRect(g_password, NULL, TRUE);
            return 0;
        default:
            break;
        }
        break;
    case WM_CLOSE:
        InterlockedExchange(&g_closing, 1);
        if (g_manager != NULL) {
            pf_forward_stop(g_manager);
            g_manager = NULL;
        }
        KillTimer(hwnd, 1);
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR command_line,
                    int show)
{
    INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_STANDARD_CLASSES};
    WNDCLASSEXW wc = {0};
    HWND hwnd;
    MSG msg;
    HDC screen;
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX |
                  WS_CLIPCHILDREN;
    RECT frame = {0, 0, 0, 0};
    int known_hosts_override = 0;

    (void)previous;
    /* Test hook: keep automated runs away from the user's real known_hosts. */
    if (command_line != NULL &&
        wcsncmp(command_line, L"--known-hosts ", 14) == 0) {
        const wchar_t *path = command_line + 14;

        if (*path == L'"') {
            size_t i = 0;

            path++;
            while (path[i] != L'\0' && path[i] != L'"' && i < 1023) {
                g_known_hosts[i] = path[i];
                i++;
            }
            g_known_hosts[i] = L'\0';
        } else {
            wcsncpy(g_known_hosts, path, 1023);
            g_known_hosts[1023] = L'\0';
        }
        known_hosts_override = g_known_hosts[0] != L'\0';
    }
    InitCommonControlsEx(&icc);
    SetProcessDPIAware();
    screen = GetDC(NULL);
    if (screen != NULL) {
        g_dpi = GetDeviceCaps(screen, LOGPIXELSX);
        ReleaseDC(NULL, screen);
    }
    if (g_dpi <= 0)
        g_dpi = 96;
    g_font = CreateFontW(-MulDiv(9, g_dpi, 72), 0, 0, 0, FW_NORMAL, FALSE,
                         FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                         CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                         DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");

    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = window_proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"PfSshTestWindow";
    wc.hIcon = LoadIconW(NULL, IDI_APPLICATION);
    wc.hIconSm = wc.hIcon;
    if (RegisterClassExW(&wc) == 0)
        return 1;

    frame.right = S(576);
    frame.bottom = S(600);
    AdjustWindowRectEx(&frame, style, FALSE, 0);
    hwnd = CreateWindowExW(0, wc.lpszClassName,
                           L"SSH 连通性测试 — 端口转发系统",
                           style,
                           CW_USEDEFAULT, CW_USEDEFAULT,
                           frame.right - frame.left, frame.bottom - frame.top,
                           NULL, NULL, instance, NULL);
    if (hwnd == NULL)
        return 1;

    pf_log_set_sink(ui_log_sink, NULL);
    pf_log_set_level(PF_LOG_INFO);
    if (!known_hosts_override &&
        pf_ssh_default_known_hosts(g_known_hosts, 1024) != 0)
        g_known_hosts[0] = L'\0';
    SetWindowTextW(g_known, g_known_hosts[0] != L'\0' ? g_known_hosts
                                                     : L"libssh 默认路径");
    log_append(L"填写服务器信息后点击“测试连接”。");
    log_append(L"密码只保存在本进程内存中，不写入磁盘；首次连接会记录服务器主机密钥。");

    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (g_font != NULL)
        DeleteObject(g_font);
    return (int)msg.wParam;
}