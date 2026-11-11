/*
 * M2 test: real SSH handshake against an in-process libssh server.
 *
 * Covered: password auth, public key auth, TOFU known_hosts, host key change
 * refusal, reconnect after the transport drops, fatal handling of bad
 * credentials.
 */
#include "mock_sshd.h"
#include "ssh_client.h"
#include "util.h"

#include <winsock2.h>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include <libssh/libssh.h>

static int failures;
static CRITICAL_SECTION g_lock;
static pf_ssh_state g_state;
static char g_detail[512];

static void check(int cond, const char *what)
{
    if (cond) {
        printf("ok   %s\n", what);
    } else {
        printf("FAIL %s\n", what);
        failures++;
    }
}

static void on_state(pf_ssh_state state, const char *detail, void *ctx)
{
    (void)ctx;
    EnterCriticalSection(&g_lock);
    g_state = state;
    snprintf(g_detail, sizeof(g_detail), "%s", detail != NULL ? detail : "");
    LeaveCriticalSection(&g_lock);
}

static pf_ssh_state current_state(void)
{
    pf_ssh_state s;

    EnterCriticalSection(&g_lock);
    s = g_state;
    LeaveCriticalSection(&g_lock);
    return s;
}

static const char *current_detail(void)
{
    return g_detail;
}

static int wait_for_state(pf_ssh_state want, DWORD timeout_ms)
{
    DWORD start = GetTickCount();

    for (;;) {
        pf_ssh_state st = current_state();

        if (st == want)
            return 0;
        if (st == PF_SSH_STOPPED)
            return -1;
        if (GetTickCount() - start > timeout_ms) {
            printf("       (wanted state %d, got %d: %s)\n", (int)want,
                   (int)st, current_detail());
            return -1;
        }
        Sleep(10);
    }
}

/* ------------------------------------------------------------------ */

static wchar_t g_dir[MAX_PATH];

static void append_uint(wchar_t *dst, unsigned long v)
{
    wchar_t tmp[24];
    int i = 0;

    if (v == 0)
        tmp[i++] = L'0';
    while (v > 0) {
        tmp[i++] = (wchar_t)(L'0' + (v % 10));
        v /= 10;
    }
    while (i > 0)
        *dst++ = tmp[--i];
    *dst = L'\0';
}

static void make_temp_dir(void)
{
    wchar_t pid[24];

    GetTempPathW(MAX_PATH, g_dir);
    wcscat(g_dir, L"pf_ssh_");
    append_uint(pid, (unsigned long)GetCurrentProcessId());
    wcscat(g_dir, pid);
    CreateDirectoryW(g_dir, NULL);
}

static void known_hosts_path(wchar_t *dst, size_t cch, const wchar_t *name)
{
    pf_path_join(dst, cch, g_dir, name);
}

static char *read_file_utf8(const wchar_t *path)
{
    char *text = NULL;
    size_t len = 0;

    if (pf_read_text_file(path, &text, &len) != 0)
        return NULL;
    return text;
}

static void fill_options(pf_ssh_options *opt, unsigned short port,
                         const wchar_t *hosts_file)
{
    memset(opt, 0, sizeof(*opt));
    snprintf(opt->host, sizeof(opt->host), "127.0.0.1");
    opt->port = port;
    snprintf(opt->user, sizeof(opt->user), "root");
    wcscpy(opt->known_hosts, hosts_file);
    opt->keepalive_ms = 300;
}

/* ------------------------------------------------------------------ */

static void test_password_and_reconnect(void)
{
    pf_mock_sshd *server = NULL;
    pf_ssh *client = NULL;
    pf_ssh_options opt;
    pf_ssh_callbacks cb;
    unsigned short port = 0;
    wchar_t hosts[MAX_PATH];
    char server_key[512];
    char *file;

    printf("\n-- password auth, TOFU, reconnect --\n");

    check(pf_mock_sshd_start(&server, "root", "s3cret", &port) == 0,
          "mock server starts");
    if (server == NULL)
        return;
    check(pf_mock_sshd_hostkey(server, server_key, sizeof(server_key)) == 0,
          "server host key available");

    known_hosts_path(hosts, MAX_PATH, L"known_hosts");
    DeleteFileW(hosts);

    fill_options(&opt, port, hosts);
    opt.password = "s3cret";
    memset(&cb, 0, sizeof(cb));
    cb.on_state = on_state;

    EnterCriticalSection(&g_lock);
    g_state = PF_SSH_IDLE;
    LeaveCriticalSection(&g_lock);

    check(pf_ssh_start(&client, &opt, &cb, NULL) == 0, "client starts");
    check(wait_for_state(PF_SSH_READY, 15000) == 0,
          "client reaches READY with password auth");
    {
        pf_ssh_info info;

        pf_ssh_get_info(client, &info);
        check(info.state == PF_SSH_READY, "get_info reports READY");
        check(strcmp(info.auth, "password") == 0,
              "get_info reports password authentication");
        check(strncmp(info.hostkey_fp, "SHA256 ", 7) == 0,
              "get_info reports the server key fingerprint");
        check(info.kex[0] != '\0', "get_info reports the key exchange algorithm");
        check(info.cipher[0] != '\0', "get_info reports the cipher");
        check(info.mac[0] == '\0', "get_info leaves MAC empty");
        check(info.connected_ms < 60000, "get_info reports the session age");
    }

    file = read_file_utf8(hosts);
    check(file != NULL, "known_hosts written on first use");
    if (file != NULL) {
        char base64[400];
        const char *sp = strchr(server_key, ' ');
        if (sp != NULL)
            snprintf(base64, sizeof(base64), "%s", sp + 1);
        else
            base64[0] = '\0';
        check(base64[0] != '\0' && strstr(file, base64) != NULL,
              "known_hosts contains the server host key");
        free(file);
    }

    check(pf_mock_sshd_connections(server) == 1, "one connection so far");
    check(pf_mock_sshd_drop_client(server) == 0, "server drops the client");

    {
        DWORD start = GetTickCount();
        int reconnected = 0;

        while (GetTickCount() - start < 15000) {
            if (pf_mock_sshd_connections(server) >= 2 &&
                current_state() == PF_SSH_READY) {
                reconnected = 1;
                break;
            }
            Sleep(20);
        }
        check(reconnected, "client reconnects after transport loss");
    }

    pf_ssh_stop(client);
    pf_mock_sshd_stop(server);
}

static void test_bad_password(void)
{
    pf_mock_sshd *server = NULL;
    pf_ssh *client = NULL;
    pf_ssh_options opt;
    pf_ssh_callbacks cb;
    unsigned short port = 0;
    wchar_t hosts[MAX_PATH];

    printf("\n-- bad password is fatal --\n");

    check(pf_mock_sshd_start(&server, "root", "s3cret", &port) == 0,
          "mock server starts");
    if (server == NULL)
        return;

    known_hosts_path(hosts, MAX_PATH, L"known_hosts_bad");
    DeleteFileW(hosts);

    fill_options(&opt, port, hosts);
    opt.password = "wrong";
    memset(&cb, 0, sizeof(cb));
    cb.on_state = on_state;

    EnterCriticalSection(&g_lock);
    g_state = PF_SSH_IDLE;
    LeaveCriticalSection(&g_lock);

    check(pf_ssh_start(&client, &opt, &cb, NULL) == 0, "client starts");
    check(wait_for_state(PF_SSH_FATAL, 15000) == 0,
          "wrong password ends in FATAL");
    check(strstr(current_detail(), "denied") != NULL,
          "detail explains the denial");

    Sleep(1500);
    check(pf_mock_sshd_connections(server) == 1,
          "no retry after authentication failure");
    check(current_state() == PF_SSH_FATAL, "state stays FATAL");

    pf_ssh_stop(client);
    pf_mock_sshd_stop(server);
}

static void test_host_key_change(void)
{
    pf_mock_sshd *server = NULL;
    pf_ssh *client = NULL;
    pf_ssh_options opt;
    pf_ssh_callbacks cb;
    unsigned short port = 0;
    wchar_t hosts[MAX_PATH];
    ssh_key other = NULL;
    char *b64 = NULL;
    FILE *f;

    printf("\n-- changed host key is refused --\n");

    check(pf_mock_sshd_start(&server, "root", "s3cret", &port) == 0,
          "mock server starts");
    if (server == NULL)
        return;

    check(ssh_pki_generate(SSH_KEYTYPE_ED25519, 0, &other) == SSH_OK,
          "generate a different key");
    if (other != NULL)
        ssh_pki_export_pubkey_base64(other, &b64);

    known_hosts_path(hosts, MAX_PATH, L"known_hosts_changed");
    f = _wfopen(hosts, L"wb");
    check(f != NULL, "write known_hosts with a different key");
    if (f != NULL && b64 != NULL)
        fprintf(f, "[127.0.0.1]:%u ssh-ed25519 %s\r\n", (unsigned)port, b64);
    if (f != NULL)
        fclose(f);

    fill_options(&opt, port, hosts);
    opt.password = "s3cret";
    memset(&cb, 0, sizeof(cb));
    cb.on_state = on_state;

    EnterCriticalSection(&g_lock);
    g_state = PF_SSH_IDLE;
    LeaveCriticalSection(&g_lock);

    check(pf_ssh_start(&client, &opt, &cb, NULL) == 0, "client starts");
    check(wait_for_state(PF_SSH_FATAL, 15000) == 0,
          "changed key ends in FATAL");
    check(strstr(current_detail(), "changed") != NULL,
          "detail mentions the host key change");

    pf_ssh_stop(client);
    pf_mock_sshd_stop(server);
    if (b64 != NULL)
        ssh_string_free_char(b64);
    if (other != NULL)
        ssh_key_free(other);
}

static void test_public_key_auth(void)
{
    pf_mock_sshd *server = NULL;
    pf_ssh *client = NULL;
    pf_ssh_options opt;
    pf_ssh_callbacks cb;
    unsigned short port = 0;
    wchar_t hosts[MAX_PATH];
    wchar_t key_path[MAX_PATH];
    ssh_key key = NULL;
    char *pem = NULL;
    FILE *f;

    printf("\n-- public key auth --\n");

    check(pf_mock_sshd_start(&server, "root", "ignored", &port) == 0,
          "mock server starts");
    if (server == NULL)
        return;

    check(ssh_pki_generate(SSH_KEYTYPE_ED25519, 0, &key) == SSH_OK,
          "generate client key");
    if (key == NULL) {
        pf_mock_sshd_stop(server);
        return;
    }
    check(ssh_pki_export_privkey_base64(key, NULL, NULL, NULL, &pem) == SSH_OK,
          "export private key (OpenSSH container)");

    known_hosts_path(key_path, MAX_PATH, L"id_ed25519");
    f = _wfopen(key_path, L"wb");
    check(f != NULL && pem != NULL, "write key file");
    if (f != NULL) {
        if (pem != NULL)
            fputs(pem, f);
        fclose(f);
    }

    known_hosts_path(hosts, MAX_PATH, L"known_hosts_key");
    DeleteFileW(hosts);

    fill_options(&opt, port, hosts);
    opt.password = NULL;
    wcscpy(opt.key_path, key_path);
    memset(&cb, 0, sizeof(cb));
    cb.on_state = on_state;

    EnterCriticalSection(&g_lock);
    g_state = PF_SSH_IDLE;
    LeaveCriticalSection(&g_lock);

    check(pf_ssh_start(&client, &opt, &cb, NULL) == 0, "client starts");
    check(wait_for_state(PF_SSH_READY, 15000) == 0,
          "public key authentication succeeds");

    pf_ssh_stop(client);
    pf_mock_sshd_stop(server);
    if (pem != NULL)
        ssh_string_free_char(pem);
    ssh_key_free(key);
}

static void test_missing_key(void)
{
    pf_mock_sshd *server = NULL;
    pf_ssh *client = NULL;
    pf_ssh_options opt;
    pf_ssh_callbacks cb;
    unsigned short port = 0;
    wchar_t hosts[MAX_PATH];

    printf("\n-- missing key file is fatal --\n");

    check(pf_mock_sshd_start(&server, "root", "ignored", &port) == 0,
          "mock server starts");
    if (server == NULL)
        return;

    known_hosts_path(hosts, MAX_PATH, L"known_hosts_missing");
    DeleteFileW(hosts);

    fill_options(&opt, port, hosts);
    opt.password = NULL;
    wcscpy(opt.key_path, L"Z:\\definitely\\missing\\id_ed25519");
    memset(&cb, 0, sizeof(cb));
    cb.on_state = on_state;

    EnterCriticalSection(&g_lock);
    g_state = PF_SSH_IDLE;
    LeaveCriticalSection(&g_lock);

    check(pf_ssh_start(&client, &opt, &cb, NULL) == 0, "client starts");
    check(wait_for_state(PF_SSH_FATAL, 15000) == 0,
          "missing key file ends in FATAL");
    check(strstr(current_detail(), "private key") != NULL,
          "detail mentions the private key");

    pf_ssh_stop(client);
    pf_mock_sshd_stop(server);
}

typedef struct {
    HANDLE done;
    volatile LONG calls;
    int status;
    char output[4097];
} exec_result;

static void exec_complete(int status, const char *output, void *opaque)
{
    exec_result *r = opaque;
    r->status = status;
    snprintf(r->output, sizeof(r->output), "%s", output);
    InterlockedIncrement(&r->calls);
    SetEvent(r->done);
}

static void test_exec_lifecycle(void)
{
    pf_mock_sshd *server = NULL;
    pf_ssh *client = NULL;
    pf_ssh_options opt;
    pf_ssh_callbacks cb = {0};
    unsigned short port = 0;
    wchar_t hosts[MAX_PATH];
    exec_result r = {0};
    exec_result queued = {0};

    printf("\n-- exec output and lifecycle --\n");
    check(pf_mock_sshd_start(&server, "root", "s3cret", &port) == 0,
          "exec mock server starts");
    if (server == NULL)
        return;
    known_hosts_path(hosts, MAX_PATH, L"known_hosts_exec");
    DeleteFileW(hosts);
    fill_options(&opt, port, hosts);
    opt.password = "s3cret";
    cb.on_state = on_state;
    EnterCriticalSection(&g_lock);
    g_state = PF_SSH_IDLE;
    LeaveCriticalSection(&g_lock);
    check(pf_ssh_start(&client, &opt, &cb, NULL) == 0, "exec client starts");
    if (client == NULL) {
        pf_mock_sshd_stop(server);
        return;
    }
    if (wait_for_state(PF_SSH_READY, 15000) != 0) {
        check(0, "exec client ready");
        pf_ssh_stop(client);
        pf_mock_sshd_stop(server);
        return;
    }
    r.done = CreateEventW(NULL, TRUE, FALSE, NULL);
    check(pf_ssh_exec(client, "mock-short", exec_complete, &r) == 0,
          "queue short command");
    check(WaitForSingleObject(r.done, 10000) == WAIT_OBJECT_0,
          "short command callback arrives");
    check(r.calls == 1 && r.status == 7 && strcmp(r.output, "ok\n") == 0,
          "short output length and exit status preserved");

    ResetEvent(r.done);
    r.calls = 0;
    r.output[0] = '\0';
    check(pf_ssh_exec(client, "mock-stderr", exec_complete, &r) == 0,
          "queue command with stderr");
    check(WaitForSingleObject(r.done, 10000) == WAIT_OBJECT_0,
          "stderr command completes");
    check(r.calls == 1 && r.status == 2 && strcmp(r.output, "out\n") == 0,
          "stderr drained without corrupting stdout");

    ResetEvent(r.done);
    r.calls = 0;
    queued.done = r.done;
    check(pf_ssh_exec(client, "mock-hang", exec_complete, &r) == 0,
          "queue unfinished command");
    check(pf_ssh_exec(client, "mock-short", exec_complete, &queued) == 0,
          "queue command behind unfinished command");
    Sleep(150);
    pf_ssh_stop(client);
    check(WaitForSingleObject(r.done, 0) == WAIT_OBJECT_0 && r.calls == 1 &&
              r.status < 0 && queued.calls == 1 && queued.status < 0,
          "stop completes active and queued commands exactly once before return");
    CloseHandle(r.done);
    pf_mock_sshd_stop(server);
    DeleteFileW(hosts);
}

typedef struct {
    CRITICAL_SECTION lock;
    char bytes[8192];
    size_t length;
} shell_capture;

static shell_capture g_shell_capture;

static void shell_output(const char *bytes, size_t length, void *opaque)
{
    shell_capture *capture = opaque;
    EnterCriticalSection(&capture->lock);
    if (length <= sizeof(capture->bytes) - capture->length - 1) {
        memcpy(capture->bytes + capture->length, bytes, length);
        capture->length += length;
        capture->bytes[capture->length] = '\0';
    }
    LeaveCriticalSection(&capture->lock);
}

static int shell_output_has(const char *needle)
{
    int found;
    EnterCriticalSection(&g_shell_capture.lock);
    found = strstr(g_shell_capture.bytes, needle) != NULL;
    LeaveCriticalSection(&g_shell_capture.lock);
    return found;
}

static int wait_for_shell_text(const char *needle, DWORD timeout_ms)
{
    DWORD start = GetTickCount();
    while (GetTickCount() - start < timeout_ms) {
        if (shell_output_has(needle))
            return 0;
        Sleep(10);
    }
    return -1;
}

static void test_shell_lifecycle(void)
{
    pf_mock_sshd *server = NULL;
    pf_ssh *client = NULL;
    pf_ssh_options opt;
    pf_ssh_callbacks cb = {0};
    unsigned short port = 0;
    unsigned cols = 0, rows = 0;
    wchar_t hosts[MAX_PATH];
    DWORD start;

    printf("\n-- interactive shell PTY lifecycle --\n");
    memset(&g_shell_capture, 0, sizeof(g_shell_capture));
    InitializeCriticalSection(&g_shell_capture.lock);
    check(pf_mock_sshd_start(&server, "root", "s3cret", &port) == 0,
          "shell mock starts on loopback");
    if (server == NULL) {
        DeleteCriticalSection(&g_shell_capture.lock);
        return;
    }
    known_hosts_path(hosts, MAX_PATH, L"known_hosts_shell");
    DeleteFileW(hosts);
    fill_options(&opt, port, hosts);
    opt.password = "s3cret";
    cb.on_state = on_state;
    EnterCriticalSection(&g_lock);
    g_state = PF_SSH_IDLE;
    LeaveCriticalSection(&g_lock);
    check(pf_ssh_start(&client, &opt, &cb, NULL) == 0,
          "shell client starts");
    if (client == NULL || wait_for_state(PF_SSH_READY, 15000) != 0) {
        check(0, "shell client reaches READY");
        if (client != NULL) pf_ssh_stop(client);
        pf_mock_sshd_stop(server);
        DeleteCriticalSection(&g_shell_capture.lock);
        return;
    }
    check(pf_ssh_shell_start(client, shell_output, &g_shell_capture, NULL) == 0,
          "shell start request queued");
    check(pf_ssh_shell_write(client, "hello\r", 6) == 0,
          "input buffers during shell startup");
    start = GetTickCount();
    while (GetTickCount() - start < 10000 &&
           pf_mock_sshd_shell_pty(server, &cols, &rows) != 0)
        Sleep(10);
    check(pf_mock_sshd_shell_pty(server, &cols, &rows) == 0 &&
              cols == 100 && rows == 30,
          "initial xterm PTY dimensions are 100 by 30");
    check(wait_for_shell_text("hello", 10000) == 0,
          "shell input reaches PTY and is echoed");
    check(pf_ssh_shell_resize(client, 120, 40) == 0,
          "window resize request accepted by client API");
    Sleep(300);
    check(pf_ssh_shell_write(client, "vim\r", 4) == 0,
          "Vim-like command reaches shell input queue");
    check(wait_for_shell_text("MOCK-VIM-SCREEN", 10000) == 0,
          "mock Vim alternate-screen payload arrives");
    {
        char escape = 0x1b;
        check(pf_ssh_shell_write(client, &escape, 1) == 0,
              "escape reaches mock Vim");
        check(wait_for_shell_text("MOCK-VIM-EXIT", 10000) == 0,
              "mock Vim alternate-screen exit payload arrives");
    }
    pf_ssh_stop(client);
    pf_mock_sshd_stop(server);
    DeleteFileW(hosts);
    DeleteCriticalSection(&g_shell_capture.lock);
}

int main(void)
{
    InitializeCriticalSection(&g_lock);
    make_temp_dir();

    test_password_and_reconnect();
    test_bad_password();
    test_host_key_change();
    test_public_key_auth();
    test_missing_key();
    test_exec_lifecycle();
    test_shell_lifecycle();

    DeleteCriticalSection(&g_lock);

    if (failures) {
        printf("\n%d failure(s)\n", failures);
        return 1;
    }
    printf("\nall ssh client tests passed\n");
    return 0;
}