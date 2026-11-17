#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <process.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "iocp.h"

static int failures;

static void check(int condition, const char *message)
{
    printf("%s %s\n", condition ? "ok  " : "FAIL", message);
    if (!condition)
        failures++;
}

static SOCKET listener(unsigned short *port)
{
    SOCKET fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in address = {0};
    int len = sizeof(address);

    if (fd == INVALID_SOCKET)
        return fd;
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(fd, (struct sockaddr *)&address, sizeof(address)) != 0 ||
        listen(fd, 4) != 0 ||
        getsockname(fd, (struct sockaddr *)&address, &len) != 0) {
        closesocket(fd);
        return INVALID_SOCKET;
    }
    *port = ntohs(address.sin_port);
    return fd;
}

typedef struct {
    SOCKET listener;
    int success;
    size_t bytes;
} echo_server;

static unsigned __stdcall echo_thread(void *opaque)
{
    echo_server *server = opaque;
    SOCKET client;
    char buffer[4096];
    DWORD timeout = 10000;
    fd_set read_set;
    struct timeval wait = {10, 0};

    FD_ZERO(&read_set);
    FD_SET(server->listener, &read_set);
    if (select(0, &read_set, NULL, NULL, &wait) <= 0)
        return 0;
    client = accept(server->listener, NULL, NULL);
    if (client == INVALID_SOCKET)
        return 0;
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, (char *)&timeout, sizeof(timeout));
    setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, (char *)&timeout, sizeof(timeout));
    for (;;) {
        int n = recv(client, buffer, sizeof(buffer), 0);
        int offset = 0;
        if (n < 0)
            break;
        if (n == 0) {
            server->success = 1;
            break;
        }
        server->bytes += (size_t)n;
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
    return 0;
}

static unsigned char payload_byte(size_t offset)
{
    return (unsigned char)((offset * 37 + offset / 251) & 255);
}

static void test_queue(void)
{
    pf_relay *r = pf_relay_create(NULL);
    void *buffer;
    const void *readable;
    size_t total = 0, n;

    check(r != NULL, "create bounded relay");
    if (r == NULL)
        return;
    while ((n = pf_relay_reserve(r, PF_RELAY_TO_LOCAL, &buffer)) != 0) {
        memset(buffer, 0x5a, n);
        total += n;
        pf_relay_commit(r, PF_RELAY_TO_LOCAL, n);
    }
    check(total == PF_RELAY_CAPACITY, "queue stops exactly at hard capacity");
    check(pf_relay_pending(r, PF_RELAY_TO_LOCAL) == PF_RELAY_CAPACITY,
          "pending reports queued bytes");
    pf_relay_eof(r, PF_RELAY_TO_LOCAL);
    check(!pf_relay_is_eof(r, PF_RELAY_TO_LOCAL), "EOF waits behind queued data");
    total = 0;
    while ((n = pf_relay_peek(r, PF_RELAY_TO_LOCAL, &readable)) != 0) {
        check(((const unsigned char *)readable)[0] == 0x5a,
              "queued payload retained");
        /* Exercise partial consumption and ring wrap. */
        n = n > 997 ? 997 : n;
        total += n;
        pf_relay_consume(r, PF_RELAY_TO_LOCAL, n);
    }
    check(total == PF_RELAY_CAPACITY && pf_relay_is_eof(r, PF_RELAY_TO_LOCAL),
          "EOF visible only after full drain");
    check(pf_relay_pending(r, PF_RELAY_TO_LOCAL) == 0,
          "pending drains with the queue");
    pf_relay_release(r);
}

static void test_echo(void)
{
    pf_iocp *engine = NULL;
    pf_relay *relay = NULL;
    echo_server server = {0};
    unsigned short port = 0;
    HANDLE thread = NULL, wake = NULL;
    size_t sent = 0, received = 0;
    const size_t total = 3 * PF_RELAY_CAPACITY + 173;
    ULONGLONG start;
    int eof = 0, identical = 1;

    check(pf_iocp_start(&engine) == 0, "start IOCP engine");
    if (engine == NULL)
        return;
    server.listener = listener(&port);
    check(server.listener != INVALID_SOCKET, "start loopback echo listener");
    if (server.listener == INVALID_SOCKET)
        goto done;
    thread = (HANDLE)_beginthreadex(NULL, 0, echo_thread, &server, 0, NULL);
    if (thread == NULL)
        goto done;
    wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    relay = pf_relay_create(wake);
    if (relay == NULL)
        goto done;
    check(pf_iocp_connect(engine, relay, port, 3000) == 0, "submit ConnectEx");
    /* Duplicated relay handle remains valid after the caller closes its handle. */
    CloseHandle(wake);
    wake = NULL;
    start = GetTickCount64();
    while (GetTickCount64() - start < 15000 && !pf_relay_error(relay)) {
        void *writable;
        const void *readable;
        size_t n;
        if (sent < total) {
            n = pf_relay_reserve(relay, PF_RELAY_TO_LOCAL, &writable);
            if (n > total - sent)
                n = total - sent;
            for (size_t i = 0; i < n; i++)
                ((unsigned char *)writable)[i] = payload_byte(sent + i);
            pf_relay_commit(relay, PF_RELAY_TO_LOCAL, n);
            sent += n;
        } else if (!eof) {
            pf_relay_eof(relay, PF_RELAY_TO_LOCAL);
            eof = 1;
        }
        n = pf_relay_peek(relay, PF_RELAY_TO_SSH, &readable);
        /* Intentionally slow, partial consumer exercises bounded backpressure. */
        if (n > 5003)
            n = 5003;
        for (size_t i = 0; i < n; i++) {
            if (received + i >= total ||
                ((const unsigned char *)readable)[i] != payload_byte(received + i))
                identical = 0;
        }
        pf_relay_consume(relay, PF_RELAY_TO_SSH, n);
        received += n;
        if (pf_relay_is_eof(relay, PF_RELAY_TO_SSH))
            break;
        Sleep(1);
    }
    check(pf_relay_is_connected(relay), "ConnectEx completed");
    check(!pf_relay_error(relay), "echo finished without transport error");
    check(identical && received == total && sent == total,
          "binary payload larger than queue limit echoed exactly");
    check(pf_relay_is_eof(relay, PF_RELAY_TO_SSH),
          "TCP half-close preserves reverse response and EOF");
done:
    pf_iocp_stop(engine);
    pf_relay_release(relay);
    if (thread != NULL) {
        WaitForSingleObject(thread, INFINITE);
        CloseHandle(thread);
        check(server.success && server.bytes == total, "echo server observed complete request and EOF");
    }
    if (server.listener != INVALID_SOCKET)
        closesocket(server.listener);
    if (wake != NULL)
        CloseHandle(wake);
    check(pf_relay_live_count() == 0, "all relay references retired after IOCP drain");
}

static void test_refused_and_cancel(void)
{
    for (int i = 0; i < 16; i++) {
        pf_iocp *engine = NULL;
        pf_relay *relay;
        unsigned short port = 0;
        SOCKET fd;
        ULONGLONG start;

        if (pf_iocp_start(&engine) != 0) {
            check(0, "start repeated cancellation engine");
            return;
        }
        fd = listener(&port);
        relay = pf_relay_create(NULL);
        if (fd == INVALID_SOCKET || relay == NULL) {
            check(0, "allocate cancellation test resources");
            pf_iocp_stop(engine);
            pf_relay_release(relay);
            if (fd != INVALID_SOCKET)
                closesocket(fd);
            return;
        }
        if (i == 0)
            closesocket(fd);
        check(pf_iocp_connect(engine, relay, port, 1000) == 0,
              "submit cancellation/refusal connection");
        if (i == 0) {
            start = GetTickCount64();
            while (!pf_relay_error(relay) && GetTickCount64() - start < 4000)
                Sleep(1);
            check(pf_relay_error(relay) != 0, "refused target publishes terminal error");
        } else if (i % 2) {
            start = GetTickCount64();
            while (!pf_relay_is_connected(relay) && !pf_relay_error(relay) &&
                   GetTickCount64() - start < 4000)
                Sleep(1);
            check(pf_relay_is_connected(relay), "connect before pending-receive cancellation");
        }
        pf_iocp_stop(engine);
        pf_relay_release(relay);
        if (i != 0)
            closesocket(fd);
        check(pf_relay_live_count() == 0,
              "cancel drains queued/connect/receive ownership");
    }
}

int main(void)
{
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0)
        return 1;
    test_queue();
    test_echo();
    test_refused_and_cancel();
    WSACleanup();
    printf("\n%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
