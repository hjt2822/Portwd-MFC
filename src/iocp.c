#include <winsock2.h>
#include <mswsock.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#include <windows.h>
#include <process.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "iocp.h"

#define PF_IOCP_CONNECTIONS 128

typedef struct {
    u_long onoff;
    u_long keepalivetime;
    u_long keepaliveinterval;
} tcp_keepalive;

typedef struct endpoint endpoint;
typedef struct {
    OVERLAPPED overlapped;
    endpoint *owner;
    unsigned kind;
    int pending;
} operation;

struct endpoint {
    endpoint *next;
    pf_relay *relay;
    SOCKET socket;
    operation connect_op, recv_op, send_op;
    unsigned short port;
    unsigned timeout_ms;
    ULONGLONG started;
    int started_connect;
    int connected;
    int closing;
    int recv_eof;
    int send_eof;
    unsigned pending;
};

struct pf_iocp {
    HANDLE port;
    HANDLE thread;
    CRITICAL_SECTION lock;
    endpoint *incoming;
    unsigned count;
    int stopping;
};

/* 功能：关闭端点并标记终结；有错误时先中止中继，再关闭套接字，重复调用安全。 */
static void close_endpoint(endpoint *e, int error)
{
    if (e->closing)
        return;
    e->closing = 1;
    if (error != 0)
        pf_relay_abort(e->relay, error);
    if (e->socket != INVALID_SOCKET) {
        closesocket(e->socket);
        e->socket = INVALID_SOCKET;
    }
    /* Operation storage and queue reservations survive cancelled I/O. */
}

/* 功能：登记一次刚提交的异步 I/O：清零 OVERLAPPED、标记挂起并增加端点未完成计数。 */
static void submitted(endpoint *e, operation *op)
{
    memset(&op->overlapped, 0, sizeof(op->overlapped));
    op->pending = 1;
    e->pending++;
}

/* 功能：注销一次已完成的异步 I/O，并递减端点未完成计数。 */
static void retire(endpoint *e, operation *op)
{
    op->pending = 0;
    e->pending--;
}

/* 功能：创建覆盖 I/O 的回环套接字并挂入完成端口，然后发起异步 ConnectEx 连接。 */
static void start_connect(pf_iocp *engine, endpoint *e)
{
    GUID guid = WSAID_CONNECTEX;
    LPFN_CONNECTEX connect_ex = NULL;
    struct sockaddr_in address;
    DWORD bytes;
    int rc;

    e->started_connect = 1;
    e->started = GetTickCount64();
    e->socket = WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, 0,
                           WSA_FLAG_OVERLAPPED);
    if (e->socket == INVALID_SOCKET)
        goto fail;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    if (bind(e->socket, (struct sockaddr *)&address, sizeof(address)) != 0)
        goto fail;
    if (CreateIoCompletionPort((HANDLE)e->socket, engine->port, 0, 0) == NULL)
        goto fail;
    if (WSAIoctl(e->socket, SIO_GET_EXTENSION_FUNCTION_POINTER,
                 &guid, sizeof(guid), &connect_ex, sizeof(connect_ex),
                 &bytes, NULL, NULL) != 0)
        goto fail;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(e->port);
    submitted(e, &e->connect_op);
    rc = connect_ex(e->socket, (struct sockaddr *)&address, sizeof(address),
                    NULL, 0, NULL, &e->connect_op.overlapped);
    if (!rc && WSAGetLastError() != WSA_IO_PENDING) {
        retire(e, &e->connect_op);
        goto fail;
    }
    return;
fail:
    close_endpoint(e, WSAGetLastError() ? WSAGetLastError() : -1);
}

/* 功能：推进端点的连接/收发状态机：检查错误和超时，投递 WSARecv/WSASend，必要时半关闭并回收连接。 */
static void drive_endpoint(pf_iocp *engine, endpoint *e)
{
    WSABUF buffer;
    DWORD bytes = 0, flags = 0;
    void *writable;
    const void *readable;
    size_t n;
    int rc;

    if (pf_relay_error(e->relay))
        close_endpoint(e, pf_relay_error(e->relay));
    if (e->closing)
        return;
    if (!e->started_connect)
        start_connect(engine, e);
    if (!e->connected) {
        if (!e->closing && GetTickCount64() - e->started >= e->timeout_ms)
            close_endpoint(e, WSAETIMEDOUT);
        return;
    }
    if (!e->recv_eof && !e->recv_op.pending) {
        n = pf_relay_reserve(e->relay, PF_RELAY_TO_SSH, &writable);
        if (n != 0) {
            buffer.buf = writable;
            buffer.len = (ULONG)n;
            submitted(e, &e->recv_op);
            rc = WSARecv(e->socket, &buffer, 1, &bytes, &flags,
                         &e->recv_op.overlapped, NULL);
            if (rc == SOCKET_ERROR && WSAGetLastError() != WSA_IO_PENDING) {
                int error = WSAGetLastError();
                retire(e, &e->recv_op);
                pf_relay_commit(e->relay, PF_RELAY_TO_SSH, 0);
                close_endpoint(e, error);
                return;
            }
        }
    }
    if (!e->send_eof && !e->send_op.pending) {
        n = pf_relay_peek(e->relay, PF_RELAY_TO_LOCAL, &readable);
        if (n != 0) {
            buffer.buf = (char *)readable;
            buffer.len = (ULONG)n;
            submitted(e, &e->send_op);
            rc = WSASend(e->socket, &buffer, 1, &bytes, 0,
                         &e->send_op.overlapped, NULL);
            if (rc == SOCKET_ERROR && WSAGetLastError() != WSA_IO_PENDING) {
                int error = WSAGetLastError();
                retire(e, &e->send_op);
                close_endpoint(e, error);
                return;
            }
        } else if (pf_relay_is_eof(e->relay, PF_RELAY_TO_LOCAL)) {
            if (shutdown(e->socket, SD_SEND) != 0) {
                close_endpoint(e, WSAGetLastError());
                return;
            }
            e->send_eof = 1;
        }
    }
    if (e->recv_eof && e->send_eof && e->pending == 0)
        close_endpoint(e, 0);
}

/* 功能：处理一次 IOCP 完成事件：连接成功时设置 TCP 选项与 keepalive，收发完成时更新中继数据、EOF 和错误状态。 */
static void completed(operation *op, DWORD bytes, int error)
{
    endpoint *e = op->owner;

    retire(e, op);
    if (op->kind == 1) {
        if (!error && !e->closing) {
            BOOL enabled = TRUE;
            tcp_keepalive keep;
            DWORD returned = 0;

            if (setsockopt(e->socket, SOL_SOCKET, SO_UPDATE_CONNECT_CONTEXT,
                           NULL, 0) != 0) {
                close_endpoint(e, WSAGetLastError());
                return;
            }
            setsockopt(e->socket, IPPROTO_TCP, TCP_NODELAY,
                       (const char *)&enabled, sizeof(enabled));
            /* A browser tab that disappears without a FIN would otherwise pin
               the SSH channel (and a server-side forwarding process) for
               hours. Keepalive turns that into a bounded failure. */
            memset(&keep, 0, sizeof(keep));
            keep.onoff = 1;
            keep.keepalivetime = 30000;
            keep.keepaliveinterval = 5000;
            WSAIoctl(e->socket, SIO_KEEPALIVE_VALS, &keep, sizeof(keep), NULL,
                     0, &returned, NULL, NULL);
            e->connected = 1;
            /* The SSH side publishes the new state and wakes itself; pushing
               a wake here would let its delayed SSH_AGAIN handling observe
               the state change mid-pump (the queues themselves stay SPSC:
               this thread only carries application bytes). */
            pf_relay_connected(e->relay);
        }
    } else if (op->kind == 2) {
        pf_relay_commit(e->relay, PF_RELAY_TO_SSH,
                        !error && !e->closing ? bytes : 0);
        /* The relay queues are single-producer; only the SSH side may call
           pf_relay_connected(). This wake tells it data is available. */
        if (bytes != 0)
            pf_relay_wake(e->relay);
        if (!error && !e->closing && bytes == 0) {
            e->recv_eof = 1;
            pf_relay_eof(e->relay, PF_RELAY_TO_SSH);
        }
    } else if (!error && !e->closing) {
        if (bytes == 0)
            error = WSAECONNRESET;
        else
            pf_relay_consume(e->relay, PF_RELAY_TO_LOCAL, bytes);
    }
    if (error && !e->closing)
        close_endpoint(e, error);
}

/* 功能：IOCP 工作线程：接收新端点、驱动其收发进度、回收已关闭端点，并循环等待完成事件。 */
static unsigned __stdcall completion_thread(void *opaque)
{
    pf_iocp *engine = opaque;
    endpoint *active = NULL;

    for (;;) {
        endpoint *incoming, **link;
        int stopping;
        DWORD bytes;
        ULONG_PTR key;
        OVERLAPPED *overlapped = NULL;
        BOOL ok;

        EnterCriticalSection(&engine->lock);
        incoming = engine->incoming;
        engine->incoming = NULL;
        stopping = engine->stopping;
        LeaveCriticalSection(&engine->lock);
        while (incoming != NULL) {
            endpoint *next = incoming->next;
            incoming->next = active;
            active = incoming;
            incoming = next;
        }
        link = &active;
        while (*link != NULL) {
            endpoint *e = *link;
            if (stopping)
                close_endpoint(e, WSA_OPERATION_ABORTED);
            drive_endpoint(engine, e);
            if (e->closing && e->pending == 0) {
                *link = e->next;
                pf_relay_release(e->relay);
                free(e);
                EnterCriticalSection(&engine->lock);
                engine->count--;
                LeaveCriticalSection(&engine->lock);
            } else {
                link = &e->next;
            }
        }
        if (stopping && active == NULL)
            break;
        /* Bounded timer also progresses capacity changes and connect timeout.
           Only this worker touches endpoint/socket state, preserving SPSC. */
        ok = GetQueuedCompletionStatus(engine->port, &bytes, &key,
                                        &overlapped, 5);
        if (overlapped != NULL) {
            operation *op = CONTAINING_RECORD(overlapped, operation, overlapped);
            completed(op, bytes, ok ? 0 : (int)GetLastError());
        }
    }
    return 0;
}

/* 功能：初始化 Winsock、完成端口与工作线程，成功时通过 out 返回 IOCP 引擎。 */
int pf_iocp_start(pf_iocp **out)
{
    pf_iocp *engine;
    WSADATA data;

    if (out == NULL)
        return -1;
    *out = NULL;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0)
        return -1;
    engine = calloc(1, sizeof(*engine));
    if (engine == NULL) {
        WSACleanup();
        return -1;
    }
    InitializeCriticalSection(&engine->lock);
    engine->port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 1);
    if (engine->port != NULL)
        engine->thread = (HANDLE)_beginthreadex(NULL, 0, completion_thread,
                                               engine, 0, NULL);
    if (engine->thread == NULL) {
        if (engine->port != NULL)
            CloseHandle(engine->port);
        DeleteCriticalSection(&engine->lock);
        free(engine);
        WSACleanup();
        return -1;
    }
    *out = engine;
    return 0;
}

/* 功能：把端点放入引擎的待处理队列并唤醒工作线程；连接和接管套接字共用，队列满或已停止时失败。 */
static int submit_endpoint(pf_iocp *engine, endpoint *e)
{
    EnterCriticalSection(&engine->lock);
    if (engine->stopping || engine->count >= PF_IOCP_CONNECTIONS) {
        LeaveCriticalSection(&engine->lock);
        return -1;
    }
    pf_relay_retain(e->relay);
    e->next = engine->incoming;
    engine->incoming = e;
    engine->count++;
    PostQueuedCompletionStatus(engine->port, 0, 0, NULL);
    LeaveCriticalSection(&engine->lock);
    return 0;
}

/* 功能：为本地回环端口创建端点并提交异步连接请求，timeout_ms 为 0 时使用默认 10 秒。 */
int pf_iocp_connect(pf_iocp *engine, pf_relay *relay,
                    unsigned short port, unsigned timeout_ms)
{
    endpoint *e;

    if (engine == NULL || relay == NULL || port == 0)
        return -1;
    e = calloc(1, sizeof(*e));
    if (e == NULL)
        return -1;
    e->socket = INVALID_SOCKET;
    e->relay = relay;
    e->port = port;
    e->timeout_ms = timeout_ms ? timeout_ms : 10000;
    e->connect_op.owner = e;
    e->connect_op.kind = 1;
    e->recv_op.owner = e;
    e->recv_op.kind = 2;
    e->send_op.owner = e;
    e->send_op.kind = 3;
    if (submit_endpoint(engine, e) != 0) {
        free(e);
        return -1;
    }
    return 0;
}

/* 功能：接管一个已连接的套接字：挂入完成端口、设置 TCP_NODELAY 与 keepalive，再交给工作线程收发。 */
int pf_iocp_attach(pf_iocp *engine, pf_relay *relay, SOCKET socket)
{
    endpoint *e;
    BOOL enabled = TRUE;
    tcp_keepalive keep;
    DWORD returned = 0;

    if (engine == NULL || relay == NULL || socket == INVALID_SOCKET)
        return -1;
    e = calloc(1, sizeof(*e));
    if (e == NULL)
        return -1;
    e->socket = socket;
    e->relay = relay;
    e->started_connect = 1;
    e->connected = 1;
    e->recv_op.owner = e;
    e->recv_op.kind = 2;
    e->send_op.owner = e;
    e->send_op.kind = 3;
    if (CreateIoCompletionPort((HANDLE)socket, engine->port, 0, 0) == NULL) {
        free(e);
        return -1;
    }
    setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, (const char *)&enabled,
               sizeof(enabled));
    /* Adopted client sockets need the same liveness bound as connected ones:
       a vanished browser must not pin an SSH channel indefinitely. */
    memset(&keep, 0, sizeof(keep));
    keep.onoff = 1;
    keep.keepalivetime = 30000;
    keep.keepaliveinterval = 5000;
    WSAIoctl(socket, SIO_KEEPALIVE_VALS, &keep, sizeof(keep), NULL, 0,
             &returned, NULL, NULL);
    /* An adopted socket is already connected: publish the state the SSH pump
       waits for before the endpoint becomes visible to the worker. */
    pf_relay_connected(relay);
    if (submit_endpoint(engine, e) != 0) {
        free(e);
        return -1;
    }
    return 0;
}

/* 功能：通知工作线程停止并等待其退出，然后释放完成端口、锁、引擎内存和 Winsock 资源。 */
void pf_iocp_stop(pf_iocp *engine)
{
    if (engine == NULL)
        return;
    EnterCriticalSection(&engine->lock);
    engine->stopping = 1;
    PostQueuedCompletionStatus(engine->port, 0, 0, NULL);
    LeaveCriticalSection(&engine->lock);
    WaitForSingleObject(engine->thread, INFINITE);
    CloseHandle(engine->thread);
    CloseHandle(engine->port);
    DeleteCriticalSection(&engine->lock);
    free(engine);
    WSACleanup();
}
