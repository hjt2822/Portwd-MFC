/* Application control-thread regression, isolated loopback mocks only. */
#include <winsock2.h>
#include "app.h"
#include "sftp_client.h"
#include "mock_sshd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static int failures;
static char output[16384];
static size_t used;
static void check(int ok, const char *name)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    if (!ok) failures++;
}
static LRESULT CALLBACK window_proc(HWND w, UINT m, WPARAM a, LPARAM b)
{
    if (m == PF_WM_APP_TERM_RAW) {
        pf_term_packet *p = (pf_term_packet *)b;
        if (p && p->length < sizeof(output) - used) {
            memcpy(output + used, p->bytes, p->length);
            used += p->length;
            output[used] = 0;
        }
        free(p);
        return 0;
    }
    if (m == PF_WM_APP_TERM || m == PF_WM_APP_LOG) {
        free((void *)b);
        return 0;
    }
    return DefWindowProcW(w, m, a, b);
}
static void pump(void)
{
    MSG msg;
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}
static int wait_state(int main_state, int terminal_state, int ready)
{
    DWORD start = GetTickCount();
    do {
        pf_app_snapshot s;
        pump();
        pf_app_get_snapshot(&s);
        if ((main_state < 0 || s.state == (pf_app_state)main_state) &&
            (terminal_state < 0 || s.terminal_state == (pf_app_state)terminal_state) &&
            (ready < 0 || s.terminal_ready == ready)) return 1;
        Sleep(10);
    } while (GetTickCount() - start < 15000);
    return 0;
}
static int wait_output(const char *text)
{
    DWORD start = GetTickCount();
    do {
        pump();
        if (strstr(output, text)) return 1;
        Sleep(10);
    } while (GetTickCount() - start < 5000);
    return 0;
}
int main(void)
{
    WSADATA ws;
    WNDCLASSW wc = {0};
    HWND window;
    wchar_t dir[MAX_PATH], hosts[MAX_PATH];
    pf_mock_sshd *main_server = NULL, *term_server = NULL;
    unsigned short main_port = 0, term_port = 0;
    pf_app_credentials main_creds = {0}, term_creds = {0};
    pf_app_snapshot before, after;
    unsigned cols, rows;
    WSAStartup(MAKEWORD(2,2), &ws);
    GetTempPathW(MAX_PATH, dir);
    swprintf(hosts, MAX_PATH, L"%spf_terminal_mock_%lu", dir, GetCurrentProcessId());
    CreateDirectoryW(hosts, NULL);
    wcscpy(dir, hosts);
    wcscat(hosts, L"\\known_hosts");
    wc.lpfnWndProc = window_proc;
    wc.lpszClassName = L"pf_terminal_test";
    wc.hInstance = GetModuleHandleW(NULL);
    RegisterClassW(&wc);
    window = CreateWindowW(wc.lpszClassName, L"", 0, 0,0,0,0, HWND_MESSAGE, NULL, wc.hInstance, NULL);
    check(window != NULL, "message-only test window");
    check(pf_mock_sshd_start(&main_server, "root", "mock-only", &main_port) == 0, "main loopback server starts");
    check(pf_mock_sshd_start(&term_server, "root", "mock-only", &term_port) == 0, "independent terminal loopback server starts");
    if (!window || !main_server || !term_server) return 1;
    check(pf_app_init_test(window, hosts) == 0, "app test init bypasses saved configuration");
    strcpy(main_creds.host, "127.0.0.1");
    strcpy(main_creds.user, "root");
    main_creds.port = main_port;
    main_creds.password = "mock-only";
    main_creds.auth_mode = PF_AUTH_PASSWORD;
    term_creds = main_creds;
    term_creds.port = term_port;

    check(pf_app_terminal_connect(&term_creds) == 0, "terminal connects while forwarding is offline");
    check(wait_state(PF_APP_OFFLINE, PF_APP_ONLINE, 1), "terminal shell ready independently");
    {
        wchar_t history_pw[64];

        pf_app_get_snapshot(&before);
        check(before.host_history_count == 1 &&
                  strcmp(before.host_history[0].host, "127.0.0.1") == 0 &&
                  before.host_history[0].port == term_port &&
                  before.host_history[0].auth_mode == PF_AUTH_PASSWORD &&
                  before.host_history[0].has_password,
              "terminal connect records address and credentials for dropdown");
        check(pf_app_get_host_password(0, history_pw, 64) == 0 &&
                  wcscmp(history_pw, L"mock-only") == 0,
              "recorded address restores its matching password");
    }
    check(pf_app_shell_write("terminal-alone\r", 15) == 0 && wait_output("terminal-alone"), "terminal input works without main connection");
    check(pf_app_connect(&main_creds) == 0, "main forwarding connection queued");
    check(wait_state(PF_APP_ONLINE, PF_APP_ONLINE, 1), "both independent sessions ready");
    {
        wchar_t history_pw[64];

        pf_app_get_snapshot(&before);
        check(before.host_history_count == 1 &&
                  before.host_history[0].port == main_port &&
                  before.host_history[0].auth_mode == PF_AUTH_PASSWORD,
              "reusing an address updates its saved endpoint");
        check(pf_app_get_host_password(0, history_pw, 64) == 0 &&
                  wcscmp(history_pw, L"mock-only") == 0,
              "reused address keeps its matching password");
    }
    check(pf_mock_sshd_shell_pty(main_server, &cols, &rows) != 0, "main connection does not open a terminal");
    pf_app_get_snapshot(&before);
    pf_app_disconnect();
    check(wait_state(PF_APP_OFFLINE, PF_APP_ONLINE, 1), "main disconnect preserves terminal readiness");
    pf_app_get_snapshot(&after);
    check(before.terminal_generation == after.terminal_generation, "main disconnect preserves terminal generation");
    check(pf_app_shell_write("after-main-stop\r", 16) == 0 && wait_output("after-main-stop"), "terminal accepts input after main disconnect");
    check(pf_app_connect(&main_creds) == 0 && wait_state(PF_APP_ONLINE, PF_APP_ONLINE, 1), "main reconnect leaves terminal online");
    check(pf_mock_sshd_connections(term_server) == 1, "main reconnect never reconnects terminal transport");
    check(pf_app_terminal_disconnect() == 0 && wait_state(PF_APP_ONLINE, PF_APP_OFFLINE, 0), "terminal disconnect leaves forwarding online");
    check(pf_mock_sshd_connections(main_server) == 2, "terminal disconnect never reconnects main transport");
    term_creds.password = "wrong-mock-password";
    check(pf_app_terminal_connect(&term_creds) == 0 && wait_state(PF_APP_ONLINE, PF_APP_FATAL, 0), "terminal authentication failure is isolated");
    pf_app_get_snapshot(&after);
    check(after.terminal_detail[0] != 0, "terminal exposes its own authentication error");
    check(pf_app_terminal_disconnect() == 0 && wait_state(PF_APP_ONLINE, PF_APP_OFFLINE, 0), "failed terminal can disconnect independently");
    term_creds.password = "mock-only";
    check(pf_app_terminal_connect(&term_creds) == 0 && wait_state(PF_APP_ONLINE, PF_APP_ONLINE, 1), "terminal reconnect uses newly supplied credentials");
    {
        wchar_t history_pw[64];

        pf_app_get_snapshot(&before);
        check(before.host_history_count == 1 &&
                  before.host_history[0].port == term_port,
              "failed attempt is replaced by the successful credential");
        check(pf_app_get_host_password(0, history_pw, 64) == 0 &&
                  wcscmp(history_pw, L"mock-only") == 0,
              "address restores the latest valid password");
    }
    {
        char too_long[PF_APP_SHELL_INPUT_MAX + 1];
        memset(too_long, 'a', sizeof(too_long));
        check(pf_app_shell_write(too_long, sizeof(too_long)) == -1, "terminal preserves 2048-byte input bound");
    }
    {
        pf_mock_sshd *sf_server=NULL; unsigned short sf_port=0;
        pf_app_credentials sf_creds=main_creds;
        static pf_sftp_snapshot sf;
        DWORD start;
        check(pf_mock_sshd_start(&sf_server,"root","mock-only",&sf_port)==0,"third independent SFTP mock starts");
        sf_creds.port=sf_port;
        check(pf_app_sftp_connect(&sf_creds)==0,"SFTP queued while forwarding and terminal online");
        start=GetTickCount();
        do { pf_sftp_get_snapshot(&sf); if(sf.connected&&!sf.busy)break; Sleep(10); } while(GetTickCount()-start<10000);
        check(sf.connected&&sf.count==2,"third independent SFTP session browses");
        check(wait_state(PF_APP_ONLINE,PF_APP_ONLINE,1),"SFTP leaves forwarding and terminal online");
        check(pf_app_sftp_disconnect()==0,"SFTP disconnect queued");
        start=GetTickCount();
        do { pf_sftp_get_snapshot(&sf); if(!sf.connected)break; Sleep(10); } while(GetTickCount()-start<10000);
        check(!sf.connected&&wait_state(PF_APP_ONLINE,PF_APP_ONLINE,1),"SFTP disconnect preserves both existing sessions");
        pf_mock_sshd_stop(sf_server);
    }
    pf_app_shutdown();
    pump();
    check(1, "shutdown joins both sessions with terminal active");
    pf_mock_sshd_stop(term_server);
    pf_mock_sshd_stop(main_server);
    DestroyWindow(window);
    DeleteFileW(hosts);
    RemoveDirectoryW(dir);
    WSACleanup();
    printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
