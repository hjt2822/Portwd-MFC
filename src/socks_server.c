#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <process.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "socks_server.h"
#include "forward.h"
#include "log.h"
#include "util.h"

#define SOCKS_BUF_SIZE 65536
#define SOCKS_REJECT_LOG_MS 10000

typedef struct socks_client {
    struct socks_client *next;
    SOCKET socket;
    SOCKET peer; /* direct-exit target, INVALID_SOCKET otherwise */
} socks_client;

static INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION g_lock;

static pf_socks_options g_options;
static pf_forward_manager *g_forward;
static SOCKET g_listener = INVALID_SOCKET;
static HANDLE g_thread;
static volatile LONG g_stop_request;
static int g_wsa_started;

static socks_client *g_clients;
static unsigned g_workers;
static unsigned g_relay_active;
static unsigned g_total;
static unsigned g_rejected;
static unsigned long long g_to_target;
static unsigned long long g_to_client;
static ULONGLONG g_reject_log_ms;
static char g_detail[256];

/* 功能：初始化 SOCKS 服务使用的全局临界区，供 InitOnce 回调执行。 */
static BOOL CALLBACK socks_lock_init(PINIT_ONCE once, PVOID param, PVOID *ctx)
{
    (void)once;
    (void)param;
    (void)ctx;
    InitializeCriticalSection(&g_lock);
    return TRUE;
}

/* 功能：确保全局临界区只初始化一次。 */
static void socks_ensure_lock(void)
{
    InitOnceExecuteOnce(&g_once, socks_lock_init, NULL, NULL);
}

/* 功能：检查 SOCKS 服务是否已收到停止请求。 */
static int socks_stopping(void)
{
    return InterlockedCompareExchange(&g_stop_request, 0, 0) != 0;
}

/* 功能：在线程锁保护下格式化并更新服务状态详情文本。 */
static void set_detail(const char *fmt, ...)
{
    va_list ap;

    EnterCriticalSection(&g_lock);
    va_start(ap, fmt);
    vsnprintf(g_detail, sizeof(g_detail), fmt, ap);
    va_end(ap);
    LeaveCriticalSection(&g_lock);
}

/* ------------------------------------------------------------------ */
/* Socket helpers                                                      */
/* ------------------------------------------------------------------ */

/* 功能：在指定毫秒超时内等待套接字可读或可写，将中断视为暂未就绪。 */
static int wait_socket(SOCKET s, int write, DWORD timeout_ms)
{
    fd_set set;
    struct timeval tv;
    int rc;

    FD_ZERO(&set);
    FD_SET(s, &set);
    tv.tv_sec = 0;
    tv.tv_usec = (long)timeout_ms * 1000;
    if (write)
        rc = select(0, NULL, &set, NULL, &tv);
    else
        rc = select(0, &set, NULL, NULL, &tv);
    if (rc == SOCKET_ERROR)
        return WSAGetLastError() == WSAEINTR ? 0 : -1;
    return rc;
}

/* 功能：在截止时间前精确读取指定字节数，并每 100 毫秒检查停止标志。 */
static int read_exact(SOCKET s, void *buf, size_t len, DWORD deadline)
{
    unsigned char *p = buf;

    while (len > 0) {
        int rc, n;

        if (GetTickCount() >= deadline || socks_stopping())
            return -1;
        rc = wait_socket(s, 0, 100);
        if (rc < 0)
            return -1;
        if (rc == 0)
            continue;
        n = recv(s, (char *)p, (int)len, 0);
        if (n == 0)
            return -1;
        if (n == SOCKET_ERROR) {
            if (WSAGetLastError() == WSAEWOULDBLOCK)
                continue;
            return -1;
        }
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

/* 功能：精确发送指定字节数，阻塞时按 100 毫秒等待并检查停止标志，出错时失败。 */
static int write_all(SOCKET s, const void *buf, size_t len)
{
    const char *p = buf;

    while (len > 0) {
        int n;

        if (socks_stopping())
            return -1;
        n = send(s, p, (int)len, 0);
        if (n > 0) {
            p += n;
            len -= (size_t)n;
            continue;
        }
        if (n == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) {
            if (wait_socket(s, 1, 100) < 0)
                return -1;
            continue;
        }
        return -1;
    }
    return 0;
}

/* 功能：向 SOCKS 客户端发送包含指定状态码的 IPv4 格式响应。 */
static void send_reply(SOCKET s, unsigned char code)
{
    unsigned char reply[10] = {5, 0, 0, 1, 0, 0, 0, 0, 0, 0};

    reply[1] = code;
    write_all(s, reply, sizeof(reply));
}

/* ------------------------------------------------------------------ */
/* Access control                                                      */
/* ------------------------------------------------------------------ */

/* 功能：提取 IPv4 或 IPv6 对端地址，并将 IPv4 映射 IPv6 地址归一化为 IPv4。 */
static int peer_bytes(const struct sockaddr_storage *peer, int *family,
                      unsigned char *addr)
{
    static const unsigned char mapped[12] = {
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff
    };

    if (peer->ss_family == AF_INET) {
        const struct sockaddr_in *in = (const struct sockaddr_in *)peer;

        memcpy(addr, &in->sin_addr, 4);
        *family = AF_INET;
        return 0;
    }
    if (peer->ss_family == AF_INET6) {
        const struct sockaddr_in6 *in6 = (const struct sockaddr_in6 *)peer;

        memcpy(addr, &in6->sin6_addr, 16);
        *family = AF_INET6;
        if (memcmp(addr, mapped, sizeof(mapped)) == 0) {
            memmove(addr, addr + 12, 4);
            *family = AF_INET;
        }
        return 0;
    }
    return -1;
}

/* 功能：将对端套接字地址转换为文本形式；无法转换时输出空字符串。 */
static void peer_text(const struct sockaddr_storage *peer, char *out,
                      size_t capacity)
{
    int family;
    unsigned char addr[16];

    out[0] = '\0';
    if (peer_bytes(peer, &family, addr) != 0)
        return;
    if (inet_ntop(family, addr, out, (socklen_t)capacity) == NULL)
        out[0] = '\0';
}

/* 功能：解析单个 IP 或 CIDR 访问控制项，并判断其是否匹配指定地址。 */
static int acl_token_match(const char *text, size_t length, int family,
                           const unsigned char *addr)
{
    char buf[128];
    char *slash;
    unsigned char base[16];
    int bits = -1;
    int full;
    int i;

    if (length == 0 || length >= sizeof(buf))
        return 0;
    memcpy(buf, text, length);
    buf[length] = '\0';

    slash = strchr(buf, '/');
    if (slash != NULL) {
        char *end = NULL;
        long value;

        *slash = '\0';
        value = strtol(slash + 1, &end, 10);
        if (end == slash + 1 || *end != '\0' || value < 0)
            return 0;
        bits = (int)value;
    }

    if ((strchr(buf, ':') != NULL ? AF_INET6 : AF_INET) != family)
        return 0;
    if (inet_pton(family, buf, base) != 1)
        return 0;

    full = family == AF_INET ? 32 : 128;
    if (bits < 0)
        bits = full;
    if (bits > full)
        return 0;

    i = bits / 8;
    if (i > 0 && memcmp(base, addr, (size_t)i) != 0)
        return 0;
    if (bits % 8) {
        unsigned char mask = (unsigned char)(0xff << (8 - bits % 8));

        if ((base[i] & mask) != (addr[i] & mask))
            return 0;
    }
    return 1;
}

/* 功能：按逗号、空白或分号分隔解析访问控制列表，判断对端是否被允许。 */
static int acl_allows(const char *list,
                      const struct sockaddr_storage *peer)
{
    int family;
    unsigned char addr[16];
    const char *p = list;

    if (list == NULL || list[0] == '\0')
        return 1;
    if (peer_bytes(peer, &family, addr) != 0)
        return 0;
    while (*p != '\0') {
        const char *start;
        size_t length;

        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' ||
               *p == ',' || *p == ';')
            p++;
        start = p;
        while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\r' &&
               *p != '\n' && *p != ',' && *p != ';')
            p++;
        length = (size_t)(p - start);
        if (length > 0 && acl_token_match(start, length, family, addr))
            return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Listener                                                            */
/* ------------------------------------------------------------------ */

/* 功能：在指定绑定地址和端口创建并监听非阻塞 TCP 套接字。 */
static SOCKET open_listener(const char *bind_addr, unsigned short port)
{
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    struct addrinfo *it;
    char service[8];
    SOCKET listener = INVALID_SOCKET;
    u_long nonblocking = 1;

    if (bind_addr == NULL || bind_addr[0] == '\0')
        bind_addr = "127.0.0.1";
    snprintf(service, sizeof(service), "%u", (unsigned)port);

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    hints.ai_flags = AI_PASSIVE | AI_NUMERICHOST;
    if (getaddrinfo(bind_addr, service, &hints, &res) != 0) {
        hints.ai_flags = AI_PASSIVE;
        if (getaddrinfo(bind_addr, service, &hints, &res) != 0)
            return INVALID_SOCKET;
    }

    for (it = res; it != NULL; it = it->ai_next) {
        listener = socket(it->ai_family, it->ai_socktype, it->ai_protocol);
        if (listener == INVALID_SOCKET)
            continue;
        if (bind(listener, it->ai_addr, (int)it->ai_addrlen) == 0 &&
            listen(listener, 32) == 0) {
            ioctlsocket(listener, FIONBIO, &nonblocking);
            break;
        }
        closesocket(listener);
        listener = INVALID_SOCKET;
    }
    freeaddrinfo(res);
    return listener;
}

/* 功能：比较凭据长度并累计公共长度内的字节差异，判断收到的凭据是否匹配。 */
static int secret_equal(const char *got, size_t got_len, const char *want)
{
    size_t want_len = strlen(want);
    size_t i;
    unsigned diff = got_len == want_len ? 0u : 1u;

    for (i = 0; i < got_len && i < want_len; i++)
        diff |= (unsigned char)(got[i] ^ want[i]);
    return diff == 0;
}

/* 功能：协商 SOCKS5 认证方式，并按配置选择无认证或用户名密码认证。 */
static int socks_greet(SOCKET s, const pf_socks_options *options,
                       DWORD deadline)
{
    unsigned char header[2];
    unsigned char methods[255];
    unsigned char reply[2];
    int offer_none = 0, offer_user = 0;
    unsigned i;

    if (read_exact(s, header, 2, deadline) != 0)
        return -1;
    if (header[0] != 5 || header[1] == 0)
        return -1;
    if (read_exact(s, methods, header[1], deadline) != 0)
        return -1;
    for (i = 0; i < header[1]; i++) {
        if (methods[i] == 0x00)
            offer_none = 1;
        else if (methods[i] == 0x02)
            offer_user = 1;
    }

    reply[0] = 5;
    if (options->auth_mode != 0) {
        if (!offer_user) {
            reply[1] = 0xff;
            write_all(s, reply, 2);
            return -1;
        }
        reply[1] = 0x02;
    } else {
        if (!offer_none) {
            reply[1] = 0xff;
            write_all(s, reply, 2);
            return -1;
        }
        reply[1] = 0x00;
    }
    return write_all(s, reply, 2) == 0 ? 0 : -1;
}

/* 功能：读取并校验 SOCKS5 用户名密码认证请求，完整校验后发送结果并清除凭据缓存。 */
static int socks_authenticate(SOCKET s, const pf_socks_options *options,
                              DWORD deadline)
{
    unsigned char header[2];
    unsigned char length;
    char user[256];
    char password[256];
    unsigned char reply[2] = {1, 1};
    int ok;

    if (read_exact(s, header, 2, deadline) != 0)
        return -1;
    if (header[0] != 1 || header[1] == 0)
        return -1;
    if (read_exact(s, user, header[1], deadline) != 0)
        return -1;
    if (read_exact(s, &length, 1, deadline) != 0)
        return -1;
    if (length == 0)
        return -1;
    if (read_exact(s, password, length, deadline) != 0)
        return -1;

    ok = secret_equal(user, header[1], options->username) &&
         secret_equal(password, length, options->password);
    if (ok)
        reply[1] = 0;
    write_all(s, reply, 2);
    SecureZeroMemory(user, sizeof(user));
    SecureZeroMemory(password, sizeof(password));
    return ok ? 0 : -1;
}

/* 功能：解析 SOCKS5 CONNECT 请求中的目标地址和端口，失败时设置响应状态码。 */
static int socks_request(SOCKET s, char *host, size_t capacity,
                         unsigned short *port, DWORD deadline,
                         unsigned char *code)
{
    unsigned char header[4];
    unsigned char raw[256];
    unsigned char port_bytes[2];

    *code = 0x01;
    if (read_exact(s, header, 4, deadline) != 0)
        return -1;
    if (header[0] != 5 || header[2] != 0)
        return -1;
    if (header[1] != 1) {
        *code = 0x07;
        return -1;
    }

    switch (header[3]) {
    case 0x01:
        if (read_exact(s, raw, 4, deadline) != 0)
            return -1;
        if (inet_ntop(AF_INET, raw, host, (socklen_t)capacity) == NULL)
            return -1;
        break;
    case 0x04:
        if (read_exact(s, raw, 16, deadline) != 0)
            return -1;
        if (inet_ntop(AF_INET6, raw, host, (socklen_t)capacity) == NULL)
            return -1;
        break;
    case 0x03: {
        unsigned char length;

        if (read_exact(s, &length, 1, deadline) != 0)
            return -1;
        if (length == 0 || (size_t)length >= capacity)
            return -1;
        if (read_exact(s, host, length, deadline) != 0)
            return -1;
        host[length] = '\0';
        break;
    }
    default:
        *code = 0x08;
        return -1;
    }

    if (read_exact(s, port_bytes, 2, deadline) != 0)
        return -1;
    *port = (unsigned short)((port_bytes[0] << 8) | port_bytes[1]);
    if (*port == 0)
        return -1;
    return 0;
}

/* 功能：将 Winsock 连接错误映射为对应的 SOCKS5 响应状态码。 */
static int connect_error_code(int error)
{
    switch (error) {
    case WSAECONNREFUSED:
        return 0x05;
    case WSAENETUNREACH:
        return 0x03;
    case WSAEHOSTUNREACH:
    case WSAETIMEDOUT:
        return 0x04;
    default:
        return 0x01;
    }
}

/* 功能：解析目标地址，以非阻塞方式连接首个可用地址，失败时设置 SOCKS 错误码。 */
static SOCKET direct_connect(const char *host, unsigned short port,
                             unsigned char *code)
{
    struct addrinfo hints;
    struct addrinfo *res = NULL;
    struct addrinfo *it;
    char service[8];
    SOCKET remote = INVALID_SOCKET;
    DWORD deadline = GetTickCount() + PF_SOCKS_SERVER_CONNECT_MS;
    u_long nonblocking = 1;
    int last_error = 0;

    *code = 0x04;
    snprintf(service, sizeof(service), "%u", (unsigned)port);
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    if (getaddrinfo(host, service, &hints, &res) != 0)
        return INVALID_SOCKET;

    for (it = res; it != NULL; it = it->ai_next) {
        int connected = 0;

        remote = socket(it->ai_family, it->ai_socktype, it->ai_protocol);
        if (remote == INVALID_SOCKET)
            continue;
        ioctlsocket(remote, FIONBIO, &nonblocking);
        if (connect(remote, it->ai_addr, (int)it->ai_addrlen) == 0) {
            connected = 1;
        } else {
            int error = WSAGetLastError();

            if (error == WSAEWOULDBLOCK || error == WSAEINPROGRESS) {
                for (;;) {
                    fd_set write_set, error_set;
                    struct timeval tv;

                    if (GetTickCount() >= deadline || socks_stopping()) {
                        last_error = WSAETIMEDOUT;
                        break;
                    }
                    FD_ZERO(&write_set);
                    FD_SET(remote, &write_set);
                    FD_ZERO(&error_set);
                    FD_SET(remote, &error_set);
                    tv.tv_sec = 0;
                    tv.tv_usec = 100 * 1000;
                    if (select(0, NULL, &write_set, &error_set, &tv) > 0) {
                        int so_error = 0;
                        int so_length = (int)sizeof(so_error);

                        if (FD_ISSET(remote, &error_set) ||
                            getsockopt(remote, SOL_SOCKET, SO_ERROR,
                                       (char *)&so_error, &so_length) != 0)
                            so_error = WSAECONNREFUSED;
                        if (so_error == 0) {
                            connected = 1;
                        } else {
                            last_error = so_error;
                        }
                        break;
                    }
                    if (WSAGetLastError() == WSAEINTR)
                        continue;
                    if (WSAGetLastError() != WSAEWOULDBLOCK) {
                        last_error = WSAGetLastError();
                        break;
                    }
                }
            } else {
                last_error = error;
            }
        }

        if (connected)
            break;
        closesocket(remote);
        remote = INVALID_SOCKET;
    }
    freeaddrinfo(res);

    if (remote == INVALID_SOCKET && last_error != 0)
        *code = (unsigned char)connect_error_code(last_error);
    return remote;
}

/* 功能：在 SOCKS 客户端与直连目标之间双向转发数据，并累计传输字节数。 */
static void direct_relay(socks_client *client, SOCKET remote)
{
    char *buffer = malloc(SOCKS_BUF_SIZE);
    unsigned long long to_target = 0;
    unsigned long long to_client = 0;

    EnterCriticalSection(&g_lock);
    g_relay_active++;
    LeaveCriticalSection(&g_lock);

    while (buffer != NULL && !socks_stopping()) {
        fd_set read_set;
        struct timeval tv;
        int rc;

        FD_ZERO(&read_set);
        FD_SET(client->socket, &read_set);
        FD_SET(remote, &read_set);
        tv.tv_sec = 0;
        tv.tv_usec = 200 * 1000;
        rc = select(0, &read_set, NULL, NULL, &tv);
        if (rc == SOCKET_ERROR) {
            if (WSAGetLastError() == WSAEINTR)
                continue;
            break;
        }
        if (rc == 0)
            continue;

        if (FD_ISSET(client->socket, &read_set)) {
            int n = recv(client->socket, buffer, SOCKS_BUF_SIZE, 0);

            if (n <= 0)
                break;
            if (write_all(remote, buffer, (size_t)n) != 0)
                break;
            to_target += (unsigned)n;
        }
        if (FD_ISSET(remote, &read_set)) {
            int n = recv(remote, buffer, SOCKS_BUF_SIZE, 0);

            if (n <= 0)
                break;
            if (write_all(client->socket, buffer, (size_t)n) != 0)
                break;
            to_client += (unsigned)n;
        }
    }

    free(buffer);
    EnterCriticalSection(&g_lock);
    g_relay_active--;
    g_to_target += to_target;
    g_to_client += to_client;
    LeaveCriticalSection(&g_lock);
}

/* 功能：完成客户端握手、认证与 CONNECT 请求，并选择 SSH 或直连出口；
   套接字成功交给 SSH 会话接管时返回 1。 */
static int serve_client(socks_client *client, const pf_socks_options *options)
{
    pf_forward_manager *forward;
    DWORD deadline = GetTickCount() + PF_SOCKS_SERVER_HANDSHAKE_MS;
    char host[256];
    unsigned short port = 0;
    unsigned char code = 0x01;
    SOCKET remote;

    if (socks_greet(client->socket, options, deadline) != 0)
        return 0;
    if (options->auth_mode != 0 &&
        socks_authenticate(client->socket, options, deadline) != 0) {
        EnterCriticalSection(&g_lock);
        g_rejected++;
        LeaveCriticalSection(&g_lock);
        return 0;
    }
    if (socks_request(client->socket, host, sizeof(host), &port, deadline,
                      &code) != 0) {
        send_reply(client->socket, code);
        return 0;
    }

    if (options->exit_mode == 0) {
        EnterCriticalSection(&g_lock);
        forward = g_forward;
        LeaveCriticalSection(&g_lock);
        if (forward == NULL) {
            send_reply(client->socket, 0x01);
            return 0;
        }
        if (pf_forward_socks_attach(forward, client->socket, host, port) != 0) {
            send_reply(client->socket, 0x01);
            return 0;
        }
        return 1;
    }

    remote = direct_connect(host, port, &code);
    if (remote == INVALID_SOCKET) {
        send_reply(client->socket, code);
        return 0;
    }
    EnterCriticalSection(&g_lock);
    client->peer = remote;
    LeaveCriticalSection(&g_lock);

    send_reply(client->socket, 0x00);
    direct_relay(client, remote);

    EnterCriticalSection(&g_lock);
    client->peer = INVALID_SOCKET;
    LeaveCriticalSection(&g_lock);
    closesocket(remote);
    return 0;
}

/* 功能：移除客户端登记并减少工作线程数，关闭其直连目标及按需关闭客户端套接字。 */
static void client_finish(socks_client *client, int close_socket)
{
    SOCKET peer;

    EnterCriticalSection(&g_lock);
    {
        socks_client **link = &g_clients;

        while (*link != NULL && *link != client)
            link = &(*link)->next;
        if (*link == client)
            *link = client->next;
    }
    peer = client->peer;
    client->peer = INVALID_SOCKET;
    if (g_workers > 0)
        g_workers--;
    LeaveCriticalSection(&g_lock);

    if (peer != INVALID_SOCKET)
        closesocket(peer);
    if (close_socket)
        closesocket(client->socket);
}

/* 功能：作为客户端线程入口处理会话，清除配置副本并释放未移交的连接资源。 */
static unsigned __stdcall client_worker(void *opaque)
{
    socks_client *client = opaque;
    pf_socks_options options;
    int handed;

    EnterCriticalSection(&g_lock);
    options = g_options;
    LeaveCriticalSection(&g_lock);

    handed = serve_client(client, &options);
    SecureZeroMemory(&options, sizeof(options));
    client_finish(client, !handed);
    free(client);
    return 0;
}

/* 功能：记录一次客户端拒绝并关闭套接字、释放尚未登记的客户端对象。 */
static void reject_client(socks_client *client)
{
    EnterCriticalSection(&g_lock);
    g_rejected++;
    LeaveCriticalSection(&g_lock);
    if (client->socket != INVALID_SOCKET)
        closesocket(client->socket);
    free(client);
}

/* 功能：检查新连接的白名单与容量限制，配置套接字并启动客户端工作线程。 */
static void accept_client(SOCKET socket, const struct sockaddr_storage *peer)
{
    char text[64];
    socks_client *client;
    HANDLE thread;
    unsigned id;
    int allowed, full;
    u_long nonblocking = 1;

    peer_text(peer, text, sizeof(text));

    EnterCriticalSection(&g_lock);
    g_total++;
    allowed = acl_allows(g_options.allow, peer);
    full = g_workers >= PF_SOCKS_SERVER_MAX_CLIENTS;
    LeaveCriticalSection(&g_lock);

    client = calloc(1, sizeof(*client));
    if (client == NULL) {
        closesocket(socket);
        return;
    }
    client->socket = socket;
    client->peer = INVALID_SOCKET;

    if (!allowed) {
        int log_it;

        EnterCriticalSection(&g_lock);
        log_it = GetTickCount64() - g_reject_log_ms >= SOCKS_REJECT_LOG_MS;
        if (log_it)
            g_reject_log_ms = GetTickCount64();
        LeaveCriticalSection(&g_lock);
        if (log_it)
            pf_log_write(PF_LOG_WARN, "SOCKS5: 拒绝来自 %s 的连接（不在白名单）",
                         text[0] != '\0' ? text : "未知地址");
        reject_client(client);
        return;
    }
    if (full) {
        pf_log_write(PF_LOG_WARN, "SOCKS5: 连接数已达上限 %d",
                     PF_SOCKS_SERVER_MAX_CLIENTS);
        reject_client(client);
        return;
    }

    ioctlsocket(socket, FIONBIO, &nonblocking);
    {
        int one = 1;

        setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, (const char *)&one,
                   (int)sizeof(one));
    }

    EnterCriticalSection(&g_lock);
    if (g_workers >= PF_SOCKS_SERVER_MAX_CLIENTS) {
        LeaveCriticalSection(&g_lock);
        reject_client(client);
        return;
    }
    client->next = g_clients;
    g_clients = client;
    g_workers++;
    LeaveCriticalSection(&g_lock);

    thread = (HANDLE)_beginthreadex(NULL, 0, client_worker, client, 0, &id);
    if (thread == NULL) {
        client_finish(client, 1);
        free(client);
        EnterCriticalSection(&g_lock);
        g_rejected++;
        LeaveCriticalSection(&g_lock);
        return;
    }
    CloseHandle(thread);
}

/* 功能：作为监听线程入口轮询并接收 TCP 连接，直到收到停止请求或监听出错。 */
static unsigned __stdcall listener_thread(void *opaque)
{
    SOCKET listener = (SOCKET)(uintptr_t)opaque;

    while (!socks_stopping()) {
        fd_set read_set;
        struct timeval tv;
        int rc;

        FD_ZERO(&read_set);
        FD_SET(listener, &read_set);
        tv.tv_sec = 0;
        tv.tv_usec = 200 * 1000;
        rc = select(0, &read_set, NULL, NULL, &tv);
        if (rc == SOCKET_ERROR) {
            int error = WSAGetLastError();

            if (error == WSAEINTR)
                continue;
            if (!socks_stopping())
                pf_log_write(PF_LOG_WARN, "SOCKS5 监听中断（错误 %d）", error);
            break;
        }
        if (rc == 0 || !FD_ISSET(listener, &read_set))
            continue;
        for (;;) {
            struct sockaddr_storage peer;
            int length = (int)sizeof(peer);
            SOCKET client = accept(listener, (struct sockaddr *)&peer, &length);

            if (client == INVALID_SOCKET)
                break;
            accept_client(client, &peer);
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */

/* 功能：停止旧服务并按配置启动独立 SOCKS5 监听，初始化出口、计数和状态信息。 */
int pf_socks_server_start(const pf_socks_options *options,
                          pf_forward_manager *forward)
{
    SOCKET listener;
    WSADATA wsa;
    HANDLE thread;
    unsigned id;
    unsigned short port;
    char bind[64];

    if (options == NULL)
        return -1;

    socks_ensure_lock();
    pf_socks_server_stop();

    EnterCriticalSection(&g_lock);
    g_options = *options;
    LeaveCriticalSection(&g_lock);

    if (!options->enabled) {
        set_detail("未启用");
        return 0;
    }
    if (options->port == 0) {
        set_detail("端口无效");
        return -1;
    }

    snprintf(bind, sizeof(bind), "%s",
             options->bind[0] != '\0' ? options->bind : "127.0.0.1");
    port = options->port;

    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        set_detail("Winsock 初始化失败");
        return -1;
    }
    listener = open_listener(bind, port);
    if (listener == INVALID_SOCKET) {
        WSACleanup();
        set_detail("监听 %s:%u 失败（端口被占用或地址无效）", bind,
                   (unsigned)port);
        return -1;
    }

    EnterCriticalSection(&g_lock);
    g_listener = listener;
    g_forward = forward;
    g_wsa_started = 1;
    InterlockedExchange(&g_stop_request, 0);
    g_total = 0;
    g_rejected = 0;
    g_relay_active = 0;
    g_to_target = 0;
    g_to_client = 0;
    g_reject_log_ms = 0;
    snprintf(g_detail, sizeof(g_detail), "监听 %s:%u · 出口 %s", bind,
             (unsigned)port,
             options->exit_mode == 0 ? "SSH 隧道" : "本机直连");
    LeaveCriticalSection(&g_lock);

    thread = (HANDLE)_beginthreadex(NULL, 0, listener_thread,
                                    (void *)(uintptr_t)listener, 0, &id);
    if (thread == NULL) {
        EnterCriticalSection(&g_lock);
        closesocket(g_listener);
        g_listener = INVALID_SOCKET;
        g_wsa_started = 0;
        snprintf(g_detail, sizeof(g_detail), "创建监听线程失败");
        LeaveCriticalSection(&g_lock);
        WSACleanup();
        return -1;
    }

    EnterCriticalSection(&g_lock);
    g_thread = thread;
    LeaveCriticalSection(&g_lock);

    pf_log_write(PF_LOG_INFO, "SOCKS5 服务监听 %s:%u（出口：%s，认证：%s）",
                 bind, (unsigned)port,
                 options->exit_mode == 0 ? "SSH 隧道" : "本机直连",
                 options->auth_mode != 0 ? "用户名/密码" : "无");
    return 0;
}

/* 功能：停止监听并唤醒所有握手和直连转发，等待工作线程退出后释放 Winsock 资源。 */
void pf_socks_server_stop(void)
{
    SOCKET listener;
    HANDLE thread;
    int wsa_started;

    socks_ensure_lock();

    EnterCriticalSection(&g_lock);
    InterlockedExchange(&g_stop_request, 1);
    listener = g_listener;
    g_listener = INVALID_SOCKET;
    thread = g_thread;
    g_thread = NULL;
    LeaveCriticalSection(&g_lock);

    if (listener != INVALID_SOCKET)
        closesocket(listener);
    if (thread != NULL) {
        WaitForSingleObject(thread, INFINITE);
        CloseHandle(thread);
    }

    /* Wake relays and handshakes so they observe the stop flag. */
    EnterCriticalSection(&g_lock);
    {
        socks_client *client;

        for (client = g_clients; client != NULL; client = client->next) {
            shutdown(client->socket, SD_BOTH);
            if (client->peer != INVALID_SOCKET)
                shutdown(client->peer, SD_BOTH);
        }
    }
    LeaveCriticalSection(&g_lock);

    for (;;) {
        int busy;

        EnterCriticalSection(&g_lock);
        busy = g_workers;
        LeaveCriticalSection(&g_lock);
        if (busy == 0)
            break;
        Sleep(10);
    }

    EnterCriticalSection(&g_lock);
    g_forward = NULL;
    g_relay_active = 0;
    g_to_target = 0;
    g_to_client = 0;
    wsa_started = g_wsa_started;
    g_wsa_started = 0;
    if (g_listener == INVALID_SOCKET && g_options.enabled)
        snprintf(g_detail, sizeof(g_detail), "已停止");
    LeaveCriticalSection(&g_lock);

    if (wsa_started)
        WSACleanup();
}

/* 功能：在线程锁保护下更新 SSH 出口所使用的转发管理器指针。 */
void pf_socks_server_set_forward(pf_forward_manager *forward)
{
    socks_ensure_lock();
    EnterCriticalSection(&g_lock);
    g_forward = forward;
    LeaveCriticalSection(&g_lock);
}

/* 功能：将服务运行状态、配置和流量计数复制到输出结构，供界面读取。 */
void pf_socks_server_get_status(pf_socks_status *out)
{
    if (out == NULL)
        return;
    memset(out, 0, sizeof(*out));
    socks_ensure_lock();

    EnterCriticalSection(&g_lock);
    out->enabled = g_options.enabled;
    out->listening = g_listener != INVALID_SOCKET;
    out->exit_mode = g_options.exit_mode;
    out->auth_mode = g_options.auth_mode;
    out->active = g_relay_active;
    out->total = g_total;
    out->rejected = g_rejected;
    out->to_target = g_to_target;
    out->to_client = g_to_client;
    snprintf(out->bind, sizeof(out->bind), "%s", g_options.bind);
    out->port = g_options.port;
    snprintf(out->detail, sizeof(out->detail), "%s", g_detail);
    LeaveCriticalSection(&g_lock);
}
