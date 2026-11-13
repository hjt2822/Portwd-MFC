#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <process.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "config.h"
#include "forward.h"
#include "mock_sshd.h"
#include "relay.h"
#include "ssh_client.h"
#include "util.h"

static int failures;
static unsigned xfer_seed;

static void check(int condition, const char *message)
{
    printf("%s %s\n", condition ? "ok  " : "FAIL", message);
    if (!condition)
        failures++;
}

static unsigned short free_port(void)
{
    SOCKET fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in addr = {0};
    int len = sizeof(addr);
    unsigned short port = 0;

    if (fd == INVALID_SOCKET)
        return 0;
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0 &&
        getsockname(fd, (struct sockaddr *)&addr, &len) == 0)
        port = ntohs(addr.sin_port);
    closesocket(fd);
    return port;
}

typedef struct {
    SOCKET listener;
    volatile LONG stopping;
    volatile LONG connections;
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
        InterlockedIncrement(&server->connections);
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

static void make_options(pf_ssh_options *opt, unsigned short ssh_port,
                         const wchar_t *hosts)
{
    memset(opt, 0, sizeof(*opt));
    strcpy(opt->host, "127.0.0.1");
    opt->port = ssh_port;
    strcpy(opt->user, "root");
    opt->password = "s3cret";
    wcscpy(opt->known_hosts, hosts);
}

static int wait_bound(pf_forward_manager *m, unsigned rule, DWORD timeout_ms)
{
    DWORD start = GetTickCount();

    while (GetTickCount() - start < timeout_ms) {
        if (pf_forward_bound_port(m, rule) != 0)
            return 0;
        if (pf_forward_state(m, NULL, 0) == PF_SSH_FATAL)
            return -1;
        Sleep(10);
    }
    return -1;
}

static SOCKET connect_to(unsigned short port)
{
    SOCKET fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in addr = {0};
    DWORD timeout = 8000;

    if (fd == INVALID_SOCKET)
        return INVALID_SOCKET;
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        closesocket(fd);
        return INVALID_SOCKET;
    }
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, (char *)&timeout, sizeof(timeout));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, (char *)&timeout, sizeof(timeout));
    return fd;
}

static int receive_exact(SOCKET fd, void *dst, size_t len)
{
    size_t done = 0;

    while (done < len) {
        int n = recv(fd, (char *)dst + done, (int)(len - done), 0);
        if (n <= 0)
            return -1;
        done += (size_t)n;
    }
    return 0;
}

/* Each connection uses its own seed so data left over by an earlier run is
   detected instead of being mistaken for a valid echo. */
typedef struct {
    SOCKET fd;
    size_t total;
    unsigned seed;
    volatile LONG ok;
    DWORD elapsed;
} xfer_job;

static unsigned char pattern_byte(size_t offset, unsigned seed)
{
    return (unsigned char)((offset * 13 + offset / 251) ^ (seed * 97));
}

static unsigned __stdcall xfer_writer(void *opaque)
{
    xfer_job *job = opaque;
    unsigned char buffer[65536];
    size_t done = 0;

    while (done < job->total) {
        size_t chunk = job->total - done;
        if (chunk > sizeof(buffer))
            chunk = sizeof(buffer);
        for (size_t i = 0; i < chunk; i++)
            buffer[i] = pattern_byte(done + i, job->seed);
        if (send(job->fd, (const char *)buffer, (int)chunk, 0) != (int)chunk) {
            InterlockedExchange(&job->ok, 0);
            return 0;
        }
        done += chunk;
    }
    if (shutdown(job->fd, SD_SEND) != 0)
        InterlockedExchange(&job->ok, 0);
    return 0;
}

static unsigned __stdcall xfer_reader(void *opaque)
{
    xfer_job *job = opaque;
    unsigned char buffer[65536];
    size_t done = 0;
    DWORD start;
    int saw_eof = 0;

    while (done < job->total) {
        int n = recv(job->fd, (char *)buffer, sizeof(buffer), 0);
        if (n <= 0) {
            InterlockedExchange(&job->ok, 0);
            return 0;
        }
        for (int i = 0; i < n; i++) {
            if (buffer[i] != pattern_byte(done + (size_t)i, job->seed)) {
                InterlockedExchange(&job->ok, 0);
                return 0;
            }
        }
        done += (size_t)n;
    }
    /* The local echo target answers our write EOF with its own EOF, and no
       trailing bytes are allowed through. */
    start = GetTickCount();
    while (GetTickCount() - start < 5000) {
        int n = recv(job->fd, (char *)buffer, sizeof(buffer), 0);
        if (n == 0) {
            saw_eof = 1;
            break;
        }
        if (n < 0) {
            InterlockedExchange(&job->ok, 0);
            return 0;
        }
        InterlockedExchange(&job->ok, 0);
        return 0;
    }
    if (!saw_eof)
        InterlockedExchange(&job->ok, 0);
    return 0;
}

/* Sends and receives concurrently: a strict send/receive lockstep measures
   round-trip latency, not forwarding throughput. The payload spans several
   SSH frames (the receive side must change its posted buffer after queuing a
   message), every byte is validated, and the half-closed write side must end
   in an EOF rather than a reset. */
static int wait_active_zero(pf_forward_manager *m, DWORD timeout_ms);

static size_t transfer_size(void)
{
    size_t frame = 1;

    while (frame <= PF_SSH_CHANNEL_MAX_PACKET)
        frame <<= 1;
    return 8 * frame;
}

static void run_transfer(SOCKET fd, const char *prefix)
{
    xfer_job job;
    HANDLE threads[2];
    DWORD wait;
    char message[256];

    memset(&job, 0, sizeof(job));
    job.fd = fd;
    job.total = transfer_size();
    job.seed = ++xfer_seed;
    job.ok = 1;
    job.elapsed = GetTickCount();
    threads[0] = (HANDLE)_beginthreadex(NULL, 0, xfer_writer, &job, 0, NULL);
    threads[1] = (HANDLE)_beginthreadex(NULL, 0, xfer_reader, &job, 0, NULL);
    if (threads[0] == NULL || threads[1] == NULL) {
        check(0, "start transfer threads");
        if (threads[0] != NULL)
            CloseHandle(threads[0]);
        if (threads[1] != NULL)
            CloseHandle(threads[1]);
        closesocket(fd);
        return;
    }
    wait = WaitForMultipleObjects(2, threads, TRUE, 30000);
    job.elapsed = GetTickCount() - job.elapsed;
    CloseHandle(threads[0]);
    CloseHandle(threads[1]);
    snprintf(message, sizeof(message),
             "%s%lu KiB binary payload echoed intact, both halves half-closed (%lu ms)",
             prefix, (unsigned long)(job.total / 1024),
             (unsigned long)job.elapsed);
    check(wait == WAIT_OBJECT_0 && job.ok, message);
    closesocket(fd);
}

static void test_exact_stats(pf_forward_manager *m, unsigned rule)
{
    pf_forward_rule_status before, after;
    unsigned long long expected = (unsigned long long)transfer_size();
    SOCKET fd = connect_to((unsigned short)pf_forward_bound_port(m, rule));
    int ok = fd != INVALID_SOCKET &&
             pf_forward_get_rule(m, rule, &before) == 0;

    check(ok, "stats: snapshot before an exact transfer");
    if (!ok) {
        if (fd != INVALID_SOCKET)
            closesocket(fd);
        return;
    }
    run_transfer(fd, "stats: ");
    check(pf_forward_get_rule(m, rule, &after) == 0,
          "stats: snapshot after the transfer");
    check(after.to_remote - before.to_remote == expected,
          "stats: to_remote equals the exact client payload");
    check(after.to_local - before.to_local == expected,
          "stats: to_local equals the exact echoed payload");
    check(after.total == before.total + 1,
          "stats: exactly one additional connection");
}

static void test_transfer(pf_forward_manager *m, unsigned rule,
                          const char *label)
{
    unsigned short port = (unsigned short)pf_forward_bound_port(m, rule);
    SOCKET fd = connect_to(port);

    check(fd != INVALID_SOCKET, label);
    if (fd == INVALID_SOCKET) {
        char detail[512] = "";
        pf_ssh_state state = pf_forward_state(m, detail, sizeof(detail));
        printf("     connect failed, state=%d bound=%u detail=%s\n",
               (int)state, pf_forward_bound_port(m, rule), detail);
        return;
    }
    run_transfer(fd, "");
}

/* SOCKS5 no-auth CONNECT. atyp 1 = IPv4 127.0.0.1, 3 = "localhost".
   Returns the reply code (0 = success) or -1 on a protocol/socket failure;
   on success *out is a socket ready for payload. */
static int socks_connect(unsigned short socks_port, unsigned char atyp,
                         unsigned short target, SOCKET *out)
{
    unsigned char request[32], reply[10];
    SOCKET fd = connect_to(socks_port);
    int len = 0;

    *out = INVALID_SOCKET;
    if (fd == INVALID_SOCKET)
        return -1;
    if (send(fd, "\x05\x01\x00", 3, 0) != 3 || receive_exact(fd, reply, 2) != 0 ||
        reply[0] != 5 || reply[1] != 0) {
        closesocket(fd);
        return -1;
    }
    request[len++] = 5;
    request[len++] = 1;
    request[len++] = 0;
    request[len++] = atyp;
    if (atyp == 1) {
        request[len++] = 127;
        request[len++] = 0;
        request[len++] = 0;
        request[len++] = 1;
    } else {
        request[len++] = 9;
        memcpy(request + len, "localhost", 9);
        len += 9;
    }
    request[len++] = (unsigned char)(target >> 8);
    request[len++] = (unsigned char)target;
    if (send(fd, (const char *)request, len, 0) != len ||
        receive_exact(fd, reply, 10) != 0 || reply[0] != 5) {
        closesocket(fd);
        return -1;
    }
    if (reply[1] != 0) {
        closesocket(fd);
        return reply[1];
    }
    *out = fd;
    return 0;
}

static void test_socks(pf_forward_manager *m, unsigned short echo_port,
                       unsigned short dead_port)
{
    unsigned short port = (unsigned short)pf_forward_socks_port(m);
    unsigned char reply[2];
    SOCKET fd;
    int rc;

    check(port != 0, "SOCKS5 listener reports its port");
    rc = socks_connect(port, 1, echo_port, &fd);
    check(rc == 0, "SOCKS5 CONNECT to IPv4 target succeeds");
    if (rc == 0)
        run_transfer(fd, "SOCKS5 IPv4: ");
    rc = socks_connect(port, 3, echo_port, &fd);
    check(rc == 0, "SOCKS5 CONNECT to domain target succeeds");
    if (rc == 0)
        run_transfer(fd, "SOCKS5 domain: ");
    rc = socks_connect(port, 1, dead_port, &fd);
    check(rc == 5, "SOCKS5 refused target answers 'connection refused'");
    /* Username/password only: the server must refuse with 0xFF. */
    fd = connect_to(port);
    check(fd != INVALID_SOCKET && send(fd, "\x05\x01\x02", 3, 0) == 3 &&
              receive_exact(fd, reply, 2) == 0 && reply[0] == 5 &&
              reply[1] == 0xFF,
          "SOCKS5 rejects clients without a no-auth method");
    if (fd != INVALID_SOCKET)
        closesocket(fd);
    check(wait_active_zero(m, 10000) == 0, "SOCKS relays retire after use");
    check(pf_forward_state(m, NULL, 0) == PF_SSH_READY,
          "SSH session survives SOCKS failures");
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

static int wait_connections(pf_mock_sshd *server, int at_least,
                            DWORD timeout_ms)
{
    DWORD start = GetTickCount();

    while (GetTickCount() - start < timeout_ms) {
        if (pf_mock_sshd_connections(server) >= at_least)
            return 0;
        Sleep(5);
    }
    return -1;
}

static int wait_active_zero(pf_forward_manager *m, DWORD timeout_ms)
{
    DWORD start = GetTickCount();

    while (GetTickCount() - start < timeout_ms) {
        if (pf_forward_active(m) == 0)
            return 0;
        Sleep(10);
    }
    return -1;
}

/* Waits until the connection is closed or reset, returning 1 on success. */
static int wait_closed(SOCKET fd, DWORD timeout_ms)
{
    char buffer[256];
    DWORD start = GetTickCount();

    while (GetTickCount() - start < timeout_ms) {
        int n = recv(fd, buffer, sizeof(buffer), 0);
        if (n == 0)
            return 1;
        if (n < 0) {
            if (WSAGetLastError() != WSAETIMEDOUT)
                return 1;
        }
    }
    return 0;
}

static void test_reconnect(pf_forward_manager *m, pf_mock_sshd *server,
                           unsigned rule, unsigned short port,
                           int connections_before)
{
    SOCKET fd = connect_to(port);
    char text[5];

    check(fd != INVALID_SOCKET, "client connects before the SSH drop");
    if (fd == INVALID_SOCKET)
        return;
    check(send(fd, "hello", 5, 0) == 5 && receive_exact(fd, text, 5) == 0,
          "echo works before the SSH drop");
    check(pf_mock_sshd_drop_client(server) == 0, "mock server drops the SSH client");
    check(wait_closed(fd, 10000), "in-flight connection is closed when SSH drops");
    closesocket(fd);
    /* The old state stays READY until the dropped socket is noticed, so wait
       for the server to accept a *new* session before checking readiness. */
    check(wait_connections(server, connections_before + 1, 15000) == 0,
          "server accepts the reconnected session");
    check(wait_ready(m, 15000) == 0, "session reconnects after the drop");
    {
        DWORD start = GetTickCount();
        int rebound = 0;
        char detail[512] = "";
        pf_ssh_state state = PF_SSH_IDLE;

        /* READY is published before the per-rule bound events are emitted. */
        while (GetTickCount() - start < 5000 && !rebound) {
            rebound = pf_forward_bound_port(m, rule) == port;
            if (!rebound) {
                state = pf_forward_state(m, detail, sizeof(detail));
                Sleep(5);
            }
        }
        check(rebound, "fixed remote port is rebound after reconnect");
        if (!rebound)
            printf("     state=%d bound=%u detail=%s\n", (int)state,
                   pf_forward_bound_port(m, rule), detail);
    }
    test_transfer(m, rule, "forwarding resumes after reconnect");
}

static void test_rule_retarget(pf_forward_manager *m, unsigned rule,
                               unsigned short port, unsigned short dead_port,
                               unsigned short echo_port)
{
    SOCKET fd;

    check(pf_forward_set_rule(m, rule, dead_port) == 0,
          "retarget a rule to a dead local port");
    fd = connect_to(port);
    check(fd != INVALID_SOCKET, "client still reaches the remote listener");
    if (fd != INVALID_SOCKET) {
        check(wait_closed(fd, 10000), "retargeted rule routes new connections");
        closesocket(fd);
    }
    check(pf_forward_set_rule(m, 99, echo_port) != 0,
          "unknown rule index is rejected");
    check(pf_forward_set_rule(m, rule, 0) != 0, "port 0 target is rejected");
    check(pf_forward_set_rule(m, rule, echo_port) == 0,
          "restore the original local target");
    test_transfer(m, rule, "forwarding works again after retargeting");
}

static void test_stress(pf_forward_manager *m, unsigned short port)
{
    unsigned char data[1024], echo[1024];
    int ok = 1;

    for (size_t round = 0; round < 8 && ok; round++) {
        SOCKET fd = connect_to(port);

        if (fd == INVALID_SOCKET) {
            ok = 0;
            break;
        }
        for (size_t i = 0; i < sizeof(data); i++)
            data[i] = pattern_byte(round * sizeof(data) + i, xfer_seed);
        if (send(fd, (const char *)data, sizeof(data), 0) != (int)sizeof(data) ||
            receive_exact(fd, echo, sizeof(echo)) != 0 ||
            memcmp(data, echo, sizeof(data)) != 0)
            ok = 0;
        shutdown(fd, SD_SEND);
        closesocket(fd);
    }
    check(ok, "repeated short connections all echo correctly");
    check(wait_active_zero(m, 10000) == 0, "all relays retire after short connections");
}

static void test_dead_target(pf_forward_manager *m, unsigned rule)
{
    unsigned short port = (unsigned short)pf_forward_bound_port(m, rule);
    SOCKET fd;
    char c = 'x', reply;
    DWORD start;
    int closed = 0;

    fd = connect_to(port);
    check(fd != INVALID_SOCKET, "remote client connects to refused-target rule");
    if (fd == INVALID_SOCKET)
        return;
    send(fd, &c, 1, 0);
    shutdown(fd, SD_SEND);
    start = GetTickCount();
    while (GetTickCount() - start < 5000) {
        int n = recv(fd, &reply, 1, 0);
        if (n <= 0) {
            closed = 1;
            break;
        }
    }
    check(closed, "single refused local target closes only its channel");
    closesocket(fd);
    check(pf_forward_state(m, NULL, 0) == PF_SSH_READY,
          "SSH session survives a refused local target");
}

static void test_rule_stats(pf_forward_manager *m, unsigned rule,
                            const char *label)
{
    pf_forward_rule_status st;

    check(pf_forward_get_rule(m, rule, &st) == 0, label);
    check(st.enabled == 1, "stats: rule is enabled");
    check(st.bound_port == pf_forward_bound_port(m, rule),
          "stats: bound port matches the rule query");
    check(st.total >= 1, "stats: accepted connection counted");
    check(st.to_remote > 0, "stats: bytes to the SSH channel counted");
    check(st.to_local > 0, "stats: bytes from the SSH channel counted");
    check(st.last_activity_ms != 0, "stats: last activity recorded");
    check(pf_forward_get_rule(m, 99, &st) != 0, "stats: unknown index rejected");
}

static int wait_unbound(pf_forward_manager *m, unsigned rule, DWORD timeout_ms)
{
    DWORD start = GetTickCount();

    while (GetTickCount() - start < timeout_ms) {
        if (pf_forward_bound_port(m, rule) == 0)
            return 0;
        Sleep(10);
    }
    return -1;
}

static void test_apply(pf_forward_manager *m, pf_rule *rules,
                       unsigned short echo_port, unsigned short fixed_port)
{
    pf_forward_rule rows[3];
    pf_forward_rule_status st;
    unsigned short socks_port = (unsigned short)pf_forward_socks_port(m);
    unsigned short moved_port = free_port();
    SOCKET fd;
    char text[5];

    rows[0].rule = rules[0];
    rows[1].rule = rules[1];
    rows[2].rule = rules[2];
    rows[0].enabled = 1;
    rows[1].enabled = 1;
    rows[2].enabled = 1;

    /* Disable one row: it leaves the SSH table, the other rows rebind. */
    check(pf_forward_set_enabled(m, 1, 0) == 0, "apply: disable one row");
    check(pf_forward_get_rule(m, 1, &st) == 0 && st.enabled == 0,
          "apply: disabled row reports enabled=0");
    check(wait_unbound(m, 1, 3000) == 0, "apply: disabled row is unbound");
    check(wait_bound(m, 0, 15000) == 0, "apply: remaining row rebinds");
    test_transfer(m, 0, "apply: rows that stay enabled keep forwarding");
    check(pf_forward_set_enabled(m, 1, 1) == 0, "apply: enable the row again");
    check(wait_bound(m, 1, 15000) == 0, "apply: re-enabled row binds again");

    /* Changing only a local target must not touch the remote listener. */
    fd = connect_to((unsigned short)pf_forward_bound_port(m, 0));
    check(fd != INVALID_SOCKET, "apply: client connects before a live apply");
    if (fd != INVALID_SOCKET) {
        check(send(fd, "hello", 5, 0) == 5 && receive_exact(fd, text, 5) == 0,
              "apply: relay works before a live apply");
        rows[1].rule.local_port = free_port();
        check(pf_forward_apply_rules(m, rows, 3, "127.0.0.1", NULL) == 0,
              "apply: retargeting a row succeeds");
        check(send(fd, "world", 5, 0) == 5 && receive_exact(fd, text, 5) == 0,
              "apply: untouched row keeps its live relay");
        closesocket(fd);
    }
    rows[1].rule.local_port = echo_port;
    check(pf_forward_apply_rules(m, rows, 3, "127.0.0.1", NULL) == 0,
          "apply: point row 1 at the echo target");
    check(wait_bound(m, 1, 15000) == 0, "apply: retargeted row rebinds");
    test_transfer(m, 1, "apply: retargeted row forwards with the new target");

    /* Validation must reject without disturbing the running set. */
    {
        pf_forward_rule bad[3];

        memcpy(bad, rows, sizeof(bad));
        bad[1].rule.remote_port = fixed_port;
        check(pf_forward_apply_rules(m, bad, 3, "127.0.0.1", NULL) != 0,
              "apply: duplicate remote port is rejected");
        memcpy(bad, rows, sizeof(bad));
        bad[1].rule.kind = PF_RULE_SOCKS;
        check(pf_forward_apply_rules(m, bad, 3, "127.0.0.1", NULL) != 0,
              "apply: a second SOCKS row is rejected");
        memcpy(bad, rows, sizeof(bad));
        bad[0].rule.local_port = 0;
        check(pf_forward_apply_rules(m, bad, 3, "127.0.0.1", NULL) != 0,
              "apply: zero local port is rejected");
        check(pf_forward_apply_rules(m, NULL, 1, "127.0.0.1", NULL) != 0,
              "apply: NULL rows are rejected");
        check(pf_forward_set_enabled(m, 99, 1) != 0,
              "apply: unknown row index is rejected");
        test_transfer(m, 0, "apply: rejected input leaves forwarding intact");
    }

    /* Repeated online toggles must not leak relays or leave the row unbound.
       Row 0 keeps a fixed remote port, so a late bind event cannot point the
       transfer at an old listener. */
    {
        int ok = 1;

        for (unsigned i = 0; i < 20; i++)
            ok &= pf_forward_set_enabled(m, 0, i % 2 == 0 ? 0 : 1) == 0;
        check(ok, "apply: 20 consecutive enable/disable cycles succeed");
        check(pf_forward_set_enabled(m, 0, 1) == 0, "apply: row settles enabled");
        check(wait_bound(m, 0, 15000) == 0,
              "apply: fixed row binds after the cycles");
        Sleep(300); /* let the session thread finish the last rebind */
        test_transfer(m, 0, "apply: forwarding works after repeated applies");
        check(wait_active_zero(m, 10000) == 0,
              "apply: no relays leak after repeated applies");
    }

    /* SOCKS rows can move, disappear and come back without a reconnect. */
    check(moved_port != 0, "apply: a free port exists for the SOCKS move");
    rows[2].rule.local_port = moved_port;
    check(pf_forward_apply_rules(m, rows, 3, "127.0.0.1", NULL) == 0,
          "apply: SOCKS listener moves to a new port");
    check(pf_forward_socks_port(m) == moved_port,
          "apply: SOCKS listener reports the new port");
    if (socks_connect(moved_port, 1, echo_port, &fd) == 0)
        run_transfer(fd, "apply: SOCKS works on the new port ");
    check(socks_connect(moved_port, 1, echo_port, &fd) == 0,
          "apply: SOCKS CONNECT before disabling the row");
    if (fd != INVALID_SOCKET) {
        check(send(fd, "hello", 5, 0) == 5 && receive_exact(fd, text, 5) == 0,
              "apply: SOCKS relay works before disabling the row");
    }
    rows[2].enabled = 0;
    check(pf_forward_apply_rules(m, rows, 3, "127.0.0.1", NULL) == 0,
          "apply: SOCKS row can be disabled");
    if (fd != INVALID_SOCKET) {
        check(wait_closed(fd, 10000),
              "apply: disabling the SOCKS row closes its active relay");
        closesocket(fd);
    }
    check(pf_forward_socks_port(m) == 0, "apply: disabled SOCKS stops listening");
    check(socks_connect(socks_port, 1, echo_port, &fd) != 0 ||
              fd == INVALID_SOCKET,
          "apply: the old SOCKS port no longer accepts");
    if (fd != INVALID_SOCKET)
        closesocket(fd);
    rows[2].enabled = 1;
    check(pf_forward_apply_rules(m, rows, 3, "127.0.0.1", NULL) == 0,
          "apply: SOCKS row restarts");
    check(pf_forward_socks_port(m) == moved_port,
          "apply: restarted SOCKS reports its port");
    if (socks_connect(moved_port, 3, echo_port, &fd) == 0)
        run_transfer(fd, "apply: restarted SOCKS relays ");
    else
        check(0, "apply: restarted SOCKS CONNECT succeeds");

    check(pf_forward_set_rule(m, 2, echo_port) != 0,
          "apply: SOCKS row cannot be retargeted");
    test_rule_stats(m, 0, "stats: row 0 after apply");
    test_rule_stats(m, 1, "stats: row 1 after apply");
}

static void test_local_forward(pf_mock_sshd *server, unsigned short ssh_port,
                               unsigned short echo_port, const wchar_t *hosts)
{
    pf_forward_manager *m = NULL;
    pf_ssh_options opt;
    pf_rule rule;
    pf_rule pair[2];
    pf_forward_rule_status st;
    unsigned short listen_port = free_port();
    SOCKET fd;
    char text[5];
    DWORD start;

    (void)server;
    memset(&rule, 0, sizeof(rule));
    rule.kind = PF_RULE_LOCAL;
    rule.local_port = listen_port;
    rule.remote_port = echo_port;
    strcpy(rule.target_host, "127.0.0.1");
    make_options(&opt, ssh_port, hosts);
    check(pf_forward_start(&m, &opt, &rule, 1, "127.0.0.1", NULL) == 0,
          "local: start a local->remote rule");
    if (m == NULL)
        return;

    check(wait_bound(m, 0, 15000) == 0, "local: loopback listener is bound");
    check(pf_forward_bound_port(m, 0) == listen_port,
          "local: listener reports the requested loopback port");

    fd = connect_to(listen_port);
    check(fd != INVALID_SOCKET, "local: client connects to 127.0.0.1 listener");
    if (fd != INVALID_SOCKET) {
        check(send(fd, "local", 5, 0) == 5 &&
              receive_exact(fd, text, 5) == 0 && memcmp(text, "local", 5) == 0,
              "local: bytes travel through SSH direct-tcpip and echo back");
        closesocket(fd);
    }

    start = GetTickCount();
    while (GetTickCount() - start < 5000 &&
           (pf_forward_get_rule(m, 0, &st) != 0 || st.total == 0))
        Sleep(10);
    check(pf_forward_get_rule(m, 0, &st) == 0 && st.total >= 1,
          "local: row counts the relayed connection");
    check(st.to_remote >= 5 && st.to_local >= 5,
          "local: row counts traffic in both directions");

    /* A dead remote target must not disturb the listener. */
    {
        pf_rule dead = rule;

        dead.remote_port = free_port(); /* nothing listens there */
        check(pf_forward_apply_rules(m, &(pf_forward_rule){dead, 1}, 1,
                                     "127.0.0.1", NULL) == 0,
              "local: retargeting the remote target applies");
        fd = connect_to(listen_port);
        check(fd != INVALID_SOCKET,
              "local: listener still accepts after a remote retarget");
        if (fd != INVALID_SOCKET)
            closesocket(fd);
        pf_forward_apply_rules(m, &(pf_forward_rule){rule, 1}, 1,
                               "127.0.0.1", NULL);
    }

    memset(pair, 0, sizeof(pair));
    pair[0] = rule;
    pair[1] = rule;
    {
        pf_forward_manager *dup = NULL;

        check(pf_forward_start(&dup, &opt, pair, 2, "127.0.0.1", NULL) != 0 &&
              dup == NULL,
              "local: duplicate loopback listen ports are rejected");
    }

    pair[1] = rule;
    pair[1].target_host[0] = '\0';
    {
        pf_forward_manager *bad = NULL;

        check(pf_forward_start(&bad, &opt, pair, 2, "127.0.0.1", NULL) != 0,
              "local: a missing target host is rejected");
    }
    pair[1] = rule;
    pair[1].kind = PF_RULE_SOCKS;
    pair[1].remote_port = 0;
    {
        pf_forward_manager *bad = NULL;

        check(pf_forward_start(&bad, &opt, pair, 2, "127.0.0.1", NULL) != 0,
              "local: a SOCKS listener cannot reuse the loopback port");
    }
    {
        pf_forward_manager *bad = NULL;
        pf_rule one = rule;

        one.remote_port = 0;
        check(pf_forward_start(&bad, &opt, &one, 1, "127.0.0.1", NULL) != 0,
              "local: a zero target port is rejected");
    }

    pf_forward_stop(m);
    check(pf_relay_live_count() == 0,
          "local: no relay objects remain after stop");
}

int main(void)
{
    WSADATA data;
    pf_mock_sshd *server = NULL;
    pf_forward_manager *manager = NULL;
    pf_ssh_options opt;
    pf_rule rules[3];
    echo_server echo = {0};
    unsigned short ssh_port = 0, echo_port = 0, fixed_port;
    wchar_t hosts[MAX_PATH], temp[MAX_PATH], pid[24];
    DWORD start;

    setvbuf(stdout, NULL, _IONBF, 0);
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0)
        return 1;
    GetTempPathW(MAX_PATH, temp);
    wcscat(temp, L"pf_fwd_");
    _snwprintf(pid, 24, L"%lu", (unsigned long)GetCurrentProcessId());
    wcscat(temp, pid);
    CreateDirectoryW(temp, NULL);
    pf_path_join(hosts, MAX_PATH, temp, L"known_hosts");
    DeleteFileW(hosts);

    check(start_echo(&echo, &echo_port) == 0, "start local echo target");
    check(pf_mock_sshd_start(&server, "root", "s3cret", &ssh_port) == 0,
          "start mock sshd");
    if (echo.listener == INVALID_SOCKET || server == NULL)
        goto done;
    {
        HANDLE thread = (HANDLE)_beginthreadex(NULL, 0, echo_thread, &echo, 0, NULL);
        if (thread == NULL) {
            check(0, "start echo thread");
            goto done;
        }
        CloseHandle(thread);
    }
    fixed_port = free_port();
    memset(rules, 0, sizeof(rules));
    rules[0].kind = PF_RULE_FORWARD;
    rules[0].remote_port = fixed_port;
    rules[0].local_port = echo_port;
    rules[1].kind = PF_RULE_FORWARD;
    rules[1].remote_port = 0;         /* ephemeral */
    rules[1].local_port = free_port(); /* nothing listens there */
    rules[2].kind = PF_RULE_SOCKS;     /* does not occupy a forward index */
    rules[2].remote_port = 0;
    rules[2].local_port = free_port();
    make_options(&opt, ssh_port, hosts);
    check(pf_forward_start(&manager, &opt, rules, 3, "127.0.0.1", NULL) == 0,
          "start forward manager");
    if (manager == NULL)
        goto done;
    check(wait_bound(manager, 0, 15000) == 0, "fixed remote port bound");
    check(wait_bound(manager, 1, 15000) == 0, "ephemeral remote port bound");
    check(pf_forward_bound_port(manager, 0) == fixed_port,
          "fixed port reported exactly as requested");
    test_transfer(manager, 0, "TCP client reaches local echo through forwarded channel");
    test_exact_stats(manager, 0);
    test_dead_target(manager, 1);
    test_transfer(manager, 0, "forwarding still works after refused target");
    test_socks(manager, echo_port, rules[1].local_port);
    test_rule_stats(manager, 0, "stats: forward row counts relayed traffic");
    test_rule_stats(manager, 2, "stats: SOCKS row counts relayed traffic");
    test_reconnect(manager, server, 0, fixed_port,
                   pf_mock_sshd_connections(server));
    test_rule_retarget(manager, 0, fixed_port, free_port(), echo_port);
    {
        int connections = pf_mock_sshd_connections(server);
        test_apply(manager, rules, echo_port, fixed_port);
        check(pf_mock_sshd_connections(server) == connections,
              "apply: editing rules retains the existing SSH connection");
    }
    test_stress(manager, fixed_port);
    {
        int connections = pf_mock_sshd_connections(server);
        SOCKET fd = connect_to(fixed_port);
        char burst[16384];

        check(fd != INVALID_SOCKET, "client connects before shutdown");
        memset(burst, 0x5a, sizeof(burst));
        if (fd != INVALID_SOCKET) {
            send(fd, burst, sizeof(burst), 0);
            start = GetTickCount();
            Sleep(20); /* let the burst reach a live relay */
            pf_forward_stop(manager);
            manager = NULL;
            check(GetTickCount() - start < 10000,
                  "stop completes during an active forwarding transfer");
            check(pf_relay_live_count() == 0,
                  "no relay objects remain after stop");
            closesocket(fd);
        }
        Sleep(300);
        check(pf_mock_sshd_connections(server) == connections,
              "no reconnect after a clean stop");
    }
    /* The mock serves one session at a time, so the local->remote check runs
       after the main manager is gone. */
    test_local_forward(server, ssh_port, echo_port, hosts);

done:
    pf_forward_stop(manager);
    if (server != NULL)
        pf_mock_sshd_stop(server);
    InterlockedExchange(&echo.stopping, 1);
    if (echo.listener != INVALID_SOCKET)
        closesocket(echo.listener);
    DeleteFileW(hosts);
    WSACleanup();
    printf("\n%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
