/*
 * Real-server acceptance check for the M3 forwarding data path.
 *
 * Everything secret is read from the environment and never appears in argv,
 * in a file, or in output:
 *
 *   PF_TEST_HOST       SSH host (required)
 *   PF_TEST_PORT       SSH port (default 22)
 *   PF_TEST_USER       user name (required)
 *   PF_TEST_PASSWORD   password (required)
 *   PF_TEST_KNOWN_HOSTS  optional known_hosts path; default is a temp file
 *
 * The remote bind address is always 127.0.0.1, so the test listener is only
 * reachable from the server itself. The remote side originates its own client
 * connection by running bash /dev/tcp through the same SSH session.
 *
 * Exit code 0 means: handshake, password authentication, TOFU persistence,
 * remote listener registration and a byte-exact echo round trip all worked.
 */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <process.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "forward.h"
#include "log.h"
#include "relay.h"
#include "util.h"

static int failures;
static int data_checks;

static void check(int condition, const char *message)
{
    printf("%s %s\n", condition ? "ok  " : "FAIL", message);
    if (!condition)
        failures++;
}

static void log_sink(pf_log_level level, const char *line, void *ctx)
{
    (void)level;
    (void)ctx;
    fprintf(stderr, "log: %s\n", line);
}

/* ---- local echo target ------------------------------------------------ */

typedef struct {
    SOCKET listener;
    volatile LONG stopping;
} echo_server;

static unsigned __stdcall echo_thread(void *opaque)
{
    echo_server *server = opaque;

    while (!server->stopping) {
        fd_set set;
        struct timeval tv = {0, 100000};
        SOCKET client;
        DWORD timeout = 10000;

        FD_ZERO(&set);
        FD_SET(server->listener, &set);
        if (select(0, &set, NULL, NULL, &tv) <= 0)
            continue;
        client = accept(server->listener, NULL, NULL);
        if (client == INVALID_SOCKET)
            continue;
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, (char *)&timeout, sizeof(timeout));
        setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, (char *)&timeout, sizeof(timeout));
        for (;;) {
            char buffer[4096];
            int n = recv(client, buffer, sizeof(buffer), 0);
            int offset = 0;
            if (n <= 0)
                break;
            while (offset < n) {
                int sent = send(client, buffer + offset, n - offset, 0);
                if (sent <= 0)
                    goto done;
                offset += sent;
            }
        }
done:
        shutdown(client, SD_SEND);
        closesocket(client);
    }
    return 0;
}

static int start_echo(echo_server *server, unsigned short *port)
{
    struct sockaddr_in addr = {0};
    int len = sizeof(addr);

    server->listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (server->listener == INVALID_SOCKET)
        return -1;
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(server->listener, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
        listen(server->listener, 8) != 0 ||
        getsockname(server->listener, (struct sockaddr *)&addr, &len) != 0)
        return -1;
    *port = ntohs(addr.sin_port);
    return 0;
}

/* ---- remote exec ------------------------------------------------------ */

typedef struct {
    HANDLE done;
    int status;
    char output[1024];
} exec_result;

static void exec_done(int status, const char *output, void *opaque)
{
    exec_result *r = opaque;

    r->status = status;
    snprintf(r->output, sizeof(r->output), "%s", output != NULL ? output : "");
    SetEvent(r->done);
}

static int run_remote(pf_forward_manager *m, const char *command,
                      exec_result *result)
{
    memset(result, 0, sizeof(*result));
    result->done = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (result->done == NULL)
        return -1;
    if (pf_forward_exec(m, command, exec_done, result) != 0) {
        CloseHandle(result->done);
        result->done = NULL;
        return -1;
    }
    if (WaitForSingleObject(result->done, 30000) != WAIT_OBJECT_0) {
        CloseHandle(result->done);
        result->done = NULL;
        return -1;
    }
    CloseHandle(result->done);
    result->done = NULL;
    return 0;
}

static int wait_ready(pf_forward_manager *m, DWORD timeout_ms)
{
    DWORD start = GetTickCount();

    while (GetTickCount() - start < timeout_ms) {
        if (pf_forward_state(m, NULL, 0) == PF_SSH_READY)
            return 0;
        Sleep(10);
    }
    return -1;
}

static int wait_bound(pf_forward_manager *m, unsigned rule, DWORD timeout_ms)
{
    DWORD start = GetTickCount();

    while (GetTickCount() - start < timeout_ms) {
        if (pf_forward_bound_port(m, rule) != 0)
            return 0;
        Sleep(10);
    }
    return -1;
}

static void print_state(pf_forward_manager *m)
{
    char detail[512] = "";
    pf_ssh_state state = pf_forward_state(m, detail, sizeof(detail));

    printf("     state=%d detail=%s\n", (int)state, detail);
}

/* Data path: the server connects to its own forwarded listener, we echo the
   bytes back through the real sshd, and the remote side prints what it read. */
static void check_echo(pf_forward_manager *m, unsigned short port)
{
    char command[512];
    exec_result result;
    int ok;

    snprintf(command, sizeof(command),
             "bash -c 'exec 3<>/dev/tcp/127.0.0.1/%u || exit 3; "
             "printf REALCHECK >&3; head -c 9 <&3'", (unsigned)port);
    if (run_remote(m, command, &result) != 0) {
        check(0, "remote echo probe completes");
        return;
    }
    if (result.status == 127 || strstr(result.output, "bash:") != NULL) {
        printf("SKIP remote data path (bash unavailable on server, exit=%d)\n",
               result.status);
        return;
    }
    ok = result.status == 0 && strcmp(result.output, "REALCHECK") == 0;
    check(ok, "9-byte payload echoed through real sshd");
    if (!ok)
        printf("     exit=%d output=\"%.*s\"\n", result.status, 200,
               result.output);
    else
        data_checks++;
}

/* 64 KiB of 'A' exercises several SSH frames and returns a checksum the local
   side can verify without transferring the payload back to this machine. */
static void check_bulk(pf_forward_manager *m, unsigned short port)
{
    static const char expected[] = "314e20944390bdb0d80b57257c3f1571";
    char command[512];
    exec_result result;
    char hash[64] = "";
    int ok;

    snprintf(command, sizeof(command),
             "bash -c 'exec 3<>/dev/tcp/127.0.0.1/%u || exit 3; "
             "head -c 65536 /dev/zero | tr \"\\0\" A >&3; "
             "head -c 65536 <&3 | md5sum'", (unsigned)port);
    if (run_remote(m, command, &result) != 0) {
        check(0, "remote bulk probe completes");
        return;
    }
    if (result.status == 127 || strstr(result.output, "bash:") != NULL) {
        printf("SKIP bulk data path (bash unavailable on server, exit=%d)\n",
               result.status);
        return;
    }
    if (result.status != 0) {
        check(0, "remote bulk probe exits 0");
        printf("     exit=%d output=\"%.*s\"\n", result.status, 200,
               result.output);
        return;
    }
    for (size_t i = 0; i < sizeof(hash) - 1 && result.output[i] != '\0'; i++) {
        char c = result.output[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
            break;
        if (c >= 'A' && c <= 'F')
            c = (char)(c - 'A' + 'a');
        hash[i] = c;
    }
    ok = strcmp(hash, expected) == 0;
    check(ok, "64 KiB payload echoed byte-exactly (md5)");
    if (!ok)
        printf("     expected=%s got=%s\n", expected, hash);
    else
        data_checks++;
}

/* ---- known_hosts persistence ----------------------------------------- */

static char *read_all(const wchar_t *path, size_t *len)
{
    FILE *f = _wfopen(path, L"rb");
    long size;
    char *buffer;

    if (f == NULL)
        return NULL;
    if (fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0 ||
        fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    buffer = malloc((size_t)size + 1);
    if (buffer == NULL) {
        fclose(f);
        return NULL;
    }
    if (fread(buffer, 1, (size_t)size, f) != (size_t)size) {
        free(buffer);
        fclose(f);
        return NULL;
    }
    buffer[size] = '\0';
    *len = (size_t)size;
    fclose(f);
    return buffer;
}

/* ---- one session ------------------------------------------------------ */

static int run_session(const pf_ssh_options *options, unsigned short echo_port,
                       const char *label, int write_key)
{
    pf_forward_manager *m = NULL;
    pf_rule rule;

    rule.kind = PF_RULE_FORWARD;
    rule.remote_port = 0; /* ask the server for an ephemeral loopback port */
    rule.local_port = echo_port;

    check(pf_forward_start(&m, options, &rule, 1, "127.0.0.1", NULL) == 0,
          label);
    if (m == NULL)
        return -1;
    if (wait_ready(m, 40000) != 0) {
        printf("FAIL %s: session did not become READY\n", label);
        print_state(m);
        pf_forward_stop(m);
        return -1;
    }
    check(1, "password-authenticated session is READY");
    if (wait_bound(m, 0, 40000) != 0) {
        printf("FAIL %s: remote listener was not registered\n", label);
        print_state(m);
        pf_forward_stop(m);
        return -1;
    }
    if (write_key)
        check(1, "server accepts a remote forward on 127.0.0.1");
    {
        unsigned short port = (unsigned short)pf_forward_bound_port(m, 0);

        printf("     remote loopback port=%u\n", (unsigned)port);
        check_echo(m, port);
        check_bulk(m, port);
    }
    pf_forward_stop(m);
    check(pf_relay_live_count() == 0, "no relay objects remain after stop");
    return 0;
}

/* ---- main ------------------------------------------------------------- */

static int env_utf8(const wchar_t *name, char *dst, size_t dst_cb, int required)
{
    wchar_t wide[1024];

    if (GetEnvironmentVariableW(name, wide, 1024) == 0) {
        if (required)
            fprintf(stderr, "missing environment variable %ls\n", name);
        return required ? -1 : 0;
    }
    return pf_wide_to_utf8(wide, dst, dst_cb) == 0 ? 1 : -1;
}

int main(void)
{
    WSADATA wsa;
    pf_ssh_options options;
    echo_server echo = {0};
    unsigned short echo_port = 0, ssh_port = 22;
    wchar_t temp[MAX_PATH], known_hosts[MAX_PATH], env_port[64];
    char host[256], user[128], password[256];
    size_t before_len = 0, after_len = 0;
    char *before = NULL, *after = NULL;
    int have_host, have_user, have_password;
    int rc = 1;

    setvbuf(stdout, NULL, _IONBF, 0);
    pf_log_set_sink(log_sink, NULL);
    pf_log_set_level(PF_LOG_INFO);

    memset(&options, 0, sizeof(options));
    memset(host, 0, sizeof(host));
    memset(user, 0, sizeof(user));
    memset(password, 0, sizeof(password));

    have_host = env_utf8(L"PF_TEST_HOST", host, sizeof(host), 1);
    have_user = env_utf8(L"PF_TEST_USER", user, sizeof(user), 1);
    have_password = env_utf8(L"PF_TEST_PASSWORD", password, sizeof(password), 1);
    if (have_host <= 0 || have_user <= 0 || have_password <= 0)
        goto done;

    if (GetEnvironmentVariableW(L"PF_TEST_PORT", env_port, 64) > 0)
        ssh_port = (unsigned short)wcstoul(env_port, NULL, 10);

    GetTempPathW(MAX_PATH, temp);
    wcscat(temp, L"pf_real_check_known_hosts");
    {
        char narrow[1024] = "";
        if (env_utf8(L"PF_TEST_KNOWN_HOSTS", narrow, sizeof(narrow), 0) == 1)
            pf_utf8_to_wide(narrow, known_hosts, MAX_PATH);
        else
            wcscpy(known_hosts, temp);
    }

    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        fprintf(stderr, "WSAStartup failed\n");
        goto done;
    }
    if (start_echo(&echo, &echo_port) != 0) {
        fprintf(stderr, "cannot start local echo target\n");
        goto done_wsa;
    }
    {
        HANDLE thread = (HANDLE)_beginthreadex(NULL, 0, echo_thread, &echo, 0, NULL);
        if (thread == NULL) {
            fprintf(stderr, "cannot start echo thread\n");
            goto done_echo;
        }
        CloseHandle(thread);
    }

    strcpy(options.host, host);
    options.port = ssh_port;
    strcpy(options.user, user);
    options.password = password;
    wcscpy(options.known_hosts, known_hosts);
    options.connect_timeout_s = 15;
    options.keepalive_ms = 15000;

    printf("real-server check: host=%s port=%u user=%s\n", host,
           (unsigned)ssh_port, user);
    printf("known_hosts=%ls\n", known_hosts);

    DeleteFileW(known_hosts);
    if (run_session(&options, echo_port, "first session connects and forwards",
                    1) != 0)
        goto done_echo;
    before = read_all(known_hosts, &before_len);
    check(before != NULL && before_len != 0,
          "unknown host key was learned (TOFU) and stored");

    if (run_session(&options, echo_port, "second session reuses the stored key",
                    0) != 0)
        goto done_echo;
    after = read_all(known_hosts, &after_len);
    check(before != NULL && after != NULL && before_len == after_len &&
              memcmp(before, after, before_len) == 0,
          "known host key is stable across sessions (no new entry)");

    check(data_checks > 0, "forwarded data path verified through the real server");
    if (failures == 0)
        printf("\nreal-server check PASSED\n");
    else
        printf("\nreal-server check FAILED (%d)\n", failures);
    rc = failures ? 1 : 0;

done_echo:
    InterlockedExchange(&echo.stopping, 1);
    if (echo.listener != INVALID_SOCKET)
        closesocket(echo.listener);
    DeleteFileW(known_hosts);
done_wsa:
    WSACleanup();
done:
    free(before);
    free(after);
    SecureZeroMemory(password, sizeof(password));
    return rc;
}