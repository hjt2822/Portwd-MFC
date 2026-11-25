/* Must precede winsock2.h: the SOCKS listener and every handshaking client
   share one select() set. */
#ifndef FD_SETSIZE
#define FD_SETSIZE 128
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <windns.h>
#include <process.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "forward.h"
#include "iocp.h"
#include "log.h"
#include "relay.h"

#define PF_FORWARD_CONNECTIONS 128
#define PF_SOCKS_CONNECTIONS 48
#define PF_SOCKS_HANDSHAKE_MS 10000
#define PF_LOCAL_CONNECTIONS 64
#define PF_LOCAL_CONNECT_WAIT_MS 10000

/* Admission control for new SSH direct-tcpip channels. Browsers pre-connect
   aggressively (six sockets per origin, plus speculative tabs); without a
   ceiling a long session can leave thousands of server-side sockets and
   channels behind and exhaust sshd's limits, after which the server refuses
   every new login. Tokens refill linearly and a burst covers page loads. */
#define PF_ADMIT_RATE 24          /* new channels per second, sustained */
#define PF_ADMIT_BURST 64         /* allowed instantly after an idle spell */
#define PF_ADMIT_INTERVAL_MS (1000u / PF_ADMIT_RATE)
#define PF_ADMIT_LOG_MS 10000     /* at most one warning per window */

/* Upper bound on how long a relay channel may sit completely idle. Browsers
   keep pre-connected sockets open forever; each one pins an SSH channel and a
   server-side socket. The SSH session itself stays alive independently, so
   dropping idle relays costs nothing and keeps the server's connection table
   from filling up over a long session.

   Two windows, because the two cases differ: a channel that never carried a
   byte is browser speculation and is reclaimed quickly, while a channel that
   carried traffic and then went quiet may be a tunnel the user is genuinely
   holding open (an SSH log-in, a database console), so it gets a much longer
   grace period before being reclaimed. */
#define PF_IDLE_TIMEOUT_MS 600000ULL   /* 10 min: never carried a byte */
#define PF_IDLE_STALL_MS 3600000ULL    /* 60 min: carried, then went silent */

/* pf_ssh_direct_open() tokens point at one of these prefixes so the session
   thread can route a completed direct-tcpip channel to its owner. */
enum {
    DIRECT_TOKEN_SOCKS = 1,
    DIRECT_TOKEN_LOCAL = 2,
    DIRECT_TOKEN_SOCKS_EXT = 3 /* external SOCKS5 server, see socks_server.c */
};

typedef struct {
    int kind;
} direct_token;

/* SOCKS5 client handshake states. Every step reads exactly the bytes it still
   needs, so the parser never consumes payload that follows CONNECT. */
enum {
    SOCKS_GREET_HEADER = 0,
    SOCKS_GREET_METHODS,
    SOCKS_REQ_HEADER,
    SOCKS_REQ_DOMAIN_LEN,
    SOCKS_REQ_ADDR,
    SOCKS_WAIT /* queued on the SSH thread; never read again here */
};

typedef struct socks_conn {
    direct_token token; /* must stay first; see local_complete routing */
    struct socks_conn *next;
    SOCKET socket;
    char host[256];
    unsigned short port;
    unsigned char buf[271]; /* max: 1 + 255 methods, or domain + port */
    size_t have;
    size_t want;
    DWORD deadline;
    int state;
    int pending; /* handed to the SSH thread; list membership only */
    unsigned char atyp;
    /* Written once by the SSH thread, read here: 1 = socket no longer ours
       (attached to IOCP or already closed), -1 = failed, socket still ours. */
    volatile LONG result;
} socks_conn;

typedef struct channel_relay {
    struct channel_relay *next;
    ssh_channel channel;
    pf_relay *relay;
    int slot; /* full rule index, -1 when the row no longer exists */
    int ext;  /* handed over by the standalone SOCKS5 server */
    LONG revoke;
    LONG epoch;
    int sent_eof;
    int read_eof;
    int aborting;
    int paused;
    int idle_expired;          /* idle limit hit; closing via pump_channel */
    ULONGLONG moved;           /* bytes carried in either direction */
    ULONGLONG moved_seen;      /* moved at the last activity refresh */
    ULONGLONG last_activity_ms;
    ULONGLONG closing_since;
} channel_relay;

/* One accepted local-forward client. The listener thread owns the socket until
   the SSH thread attaches it to IOCP (result 1) or reports failure (-1). */
typedef struct local_conn {
    direct_token token; /* must stay first; see local_complete routing */
    struct local_conn *next;
    SOCKET socket;
    int slot;
    int pending; /* handed to the SSH thread; list membership only */
    DWORD deadline;
    volatile LONG result;
} local_conn;

typedef struct {
    SOCKET socket;
    int slot;
    unsigned short port;
} local_listener;

/* One UI row. Counters are updated from the woken IOCP threads, the SSH
   thread and the control thread, hence the interlocked access. */
typedef struct {
    pf_rule rule;
    int enabled;
    volatile LONG bound;
    volatile LONG active;
    volatile LONG total;
    volatile LONG revoke;      /* bumped when the row is removed or redefined */
    volatile LONG stats_epoch; /* bumped when the counters restart */
    volatile LONG64 to_remote;
    volatile LONG64 to_local;
    volatile LONG64 last_activity;
} forward_slot;

#define PF_NO_SLOT ((unsigned)-1)

struct pf_forward_manager {
    pf_ssh *ssh;
    pf_iocp *iocp;
    HANDLE wake;
    HANDLE initialized;
    forward_slot slots[PF_CONFIG_MAX_RULES];
    unsigned count; /* full indexes, SOCKS included */
    unsigned forward_count;
    unsigned forward_index[PF_CONFIG_MAX_RULES]; /* SSH table index -> slot */
    volatile LONG socks_slot; /* slot index, -1 when absent */
    char remote_bind[64];
    char socks_bind[64];
    volatile LONG socks_port;
    volatile LONG socks_retiring; /* refuse new direct opens while rebuilding */
    volatile LONG prefer_ipv6;    /* SOCKS5 SSH exits resolve AAAA first */
    volatile LONG active;         /* all relay channels, forward + SOCKS */
    CRITICAL_SECTION rules_lock;
    CRITICAL_SECTION admit_lock;
    channel_relay *channels; /* created on the SSH thread; drained by stop */

    /* Token bucket for new direct-tcpip channels. A browser that opens
       connections in a tight loop would otherwise fill the server's
       connection tracking table (and pin sshd channels) until the machine
       stops answering. Bytes per bucket, refilled linearly. */
    LONG admit_tokens;
    ULONGLONG admit_refill_ms;
    ULONGLONG admit_log_ms;
    unsigned admit_rejected;

    /* Idle relays reclaimed after PF_IDLE_TIMEOUT_MS (diagnostics only). */
    ULONGLONG idle_log_ms;
    unsigned idle_closed;

    /* SOCKS5 listener and handshaking clients. The list is owned by the SOCKS
       thread; the SSH thread only writes each entry's `result`. */
    SOCKET socks_listener;
    HANDLE socks_thread;
    HANDLE socks_stop;
    socks_conn *socks_conns;
    unsigned socks_count;

    /* local->remote loopback listeners. Owned by the listener thread except
       for the socket array, which is only touched by the control thread. */
    local_listener local_listeners[PF_CONFIG_MAX_RULES];
    unsigned local_listener_count;
    HANDLE local_thread;
    HANDLE local_stop;
    local_conn *local_conns;
    unsigned local_count;
    volatile LONG local_retiring; /* refuse new direct opens while rebuilding */

    /* Clients handed over by the standalone SOCKS5 server (socks_server.c).
       The list is touched by the accepting thread, the SSH thread and stop,
       hence the dedicated lock. */
    CRITICAL_SECTION ext_lock;
    int ext_stopping;
    socks_conn *ext_conns;
    volatile LONG ext_active;
    volatile LONG64 ext_to_remote;
    volatile LONG64 ext_to_local;
};

static void slot_attach(pf_forward_manager *m, channel_relay *c, int slot)
{
    c->slot = slot;
    if (slot >= 0) {
        c->revoke = InterlockedCompareExchange(&m->slots[slot].revoke, 0, 0);
        c->epoch = InterlockedCompareExchange(&m->slots[slot].stats_epoch, 0, 0);
        InterlockedIncrement(&m->slots[slot].active);
        InterlockedIncrement(&m->slots[slot].total);
    }
}

static void slot_add_stats(pf_forward_manager *m, channel_relay *c,
                           int to_remote, size_t bytes)
{
    forward_slot *slot;

    if (bytes == 0)
        return;
    if (c->ext) {
        if (to_remote)
            InterlockedExchangeAdd64(&m->ext_to_remote, (LONG64)bytes);
        else
            InterlockedExchangeAdd64(&m->ext_to_local, (LONG64)bytes);
    }
    if (c->slot < 0)
        return;
    slot = &m->slots[c->slot];
    if (c->epoch != InterlockedCompareExchange(&slot->stats_epoch, 0, 0))
        return;
    if (to_remote)
        InterlockedExchangeAdd64(&slot->to_remote, (LONG64)bytes);
    else
        InterlockedExchangeAdd64(&slot->to_local, (LONG64)bytes);
    InterlockedExchange64(&slot->last_activity, (LONG64)GetTickCount64());
}

static void dispose_channel(pf_forward_manager *m, channel_relay *c, int abort)
{
    if (abort)
        pf_relay_abort(c->relay, -1);
    pf_ssh_channel_free(c->channel);
    pf_relay_release(c->relay);
    if (c->slot >= 0) {
        InterlockedDecrement(&m->slots[c->slot].active);
        InterlockedExchange64(&m->slots[c->slot].last_activity,
                              (LONG64)GetTickCount64());
    }
    if (c->ext)
        InterlockedDecrement(&m->ext_active);
    InterlockedDecrement(&m->active);
    free(c);
}

/* ------------------------------------------------------------------ */
/* SOCKS5                                                             */
/* ------------------------------------------------------------------ */

static int admit_channel(pf_forward_manager *m);
static void admit_refund(pf_forward_manager *m);

/* Resolves host to a numeric IPv6 address when one exists. Returns 1 and
   fills out when it found an AAAA record; 0 leaves the caller's host intact
   (IPv4 literal, no AAAA, or already a literal IPv6 address).
   getaddrinfo() with AF_INET6 hides AAAA records on machines without a global
   IPv6 address, so query the DNS client directly instead. */
static int socks_ipv6_target(const char *host, char *out, size_t capacity)
{
    PDNS_RECORD rec = NULL;
    PDNS_RECORD it;
    wchar_t wide[256];
    wchar_t text[64];
    unsigned char probe[4];
    int found = 0;

    if (host == NULL || host[0] == '\0' || strchr(host, ':') != NULL)
        return 0;
    if (inet_pton(AF_INET, host, probe) == 1)
        return 0;
    if (MultiByteToWideChar(CP_UTF8, 0, host, -1, wide,
                            (int)(sizeof(wide) / sizeof(wide[0]))) <= 0)
        return 0;
    if (DnsQuery_W(wide, DNS_TYPE_AAAA, DNS_QUERY_STANDARD, NULL, &rec, NULL) !=
        0)
        return 0;
    for (it = rec; it != NULL; it = it->pNext) {
        if (it->wType != DNS_TYPE_AAAA)
            continue;
        if (InetNtopW(AF_INET6, &it->Data.AAAA.Ip6Address, text,
                      (DWORD)(sizeof(text) / sizeof(text[0]))) == NULL)
            continue;
        if (WideCharToMultiByte(CP_UTF8, 0, text, -1, out, (int)capacity, NULL,
                                NULL) <= 0)
            continue;
        found = 1;
        break;
    }
    DnsRecordListFree(rec, DnsFreeRecordList);
    return found;
}

static void socks_send(SOCKET s, const unsigned char *data, int len)
{
    /* Greeting and reply frames are tiny and loopback-bound; a client that
       stops reading is dropped by the handshake deadline instead. */
    send(s, (const char *)data, len, 0);
}

static void socks_send_reply(SOCKET s, unsigned char code)
{
    unsigned char reply[10] = {5, 0, 0, 1, 0, 0, 0, 0, 0, 0};

    reply[1] = code;
    socks_send(s, reply, (int)sizeof(reply));
}

/* Reads exactly want - have bytes: 1 complete, 0 need more, -1 failure. */
static int socks_read(socks_conn *c)
{
    for (;;) {
        int n;

        if (c->have == c->want)
            return 1;
        n = recv(c->socket, (char *)c->buf + c->have,
                 (int)(c->want - c->have), 0);
        if (n == 0)
            return -1;
        if (n == SOCKET_ERROR) {
            int error = WSAGetLastError();

            if (error == WSAEWOULDBLOCK)
                return 0;
            return -1;
        }
        c->have += (size_t)n;
    }
}

/* Advances the handshake. 1 = request handed to the SSH thread (pending),
   0 = needs more bytes, -1 = drop the client (a reply may already be sent). */
static int socks_advance(pf_forward_manager *m, socks_conn *c)
{
    for (;;) {
        int rc;

        if (c->have < c->want) {
            rc = socks_read(c);
            if (rc <= 0)
                return rc;
        }
        switch (c->state) {
        case SOCKS_GREET_HEADER:
            if (c->buf[0] != 5 || c->buf[1] == 0)
                return -1;
            c->want = c->buf[1];
            c->have = 0;
            c->state = SOCKS_GREET_METHODS;
            break;
        case SOCKS_GREET_METHODS: {
            unsigned char reply[2] = {5, 0xFF};
            int none = 0;

            for (size_t i = 0; i < c->want; i++)
                if (c->buf[i] == 0)
                    none = 1;
            if (none)
                reply[1] = 0;
            socks_send(c->socket, reply, 2);
            if (!none)
                return -1;
            c->want = 4;
            c->have = 0;
            c->state = SOCKS_REQ_HEADER;
            break;
        }
        case SOCKS_REQ_HEADER:
            if (c->buf[0] != 5 || c->buf[2] != 0)
                return -1;
            if (c->buf[1] != 1) { /* only CONNECT */
                socks_send_reply(c->socket, 7);
                return -1;
            }
            c->atyp = c->buf[3];
            c->have = 0;
            if (c->atyp == 1) {
                c->want = 6;
                c->state = SOCKS_REQ_ADDR;
            } else if (c->atyp == 4) {
                c->want = 18;
                c->state = SOCKS_REQ_ADDR;
            } else if (c->atyp == 3) {
                c->want = 1;
                c->state = SOCKS_REQ_DOMAIN_LEN;
            } else {
                socks_send_reply(c->socket, 8);
                return -1;
            }
            break;
        case SOCKS_REQ_DOMAIN_LEN:
            if (c->buf[0] == 0) {
                socks_send_reply(c->socket, 1);
                return -1;
            }
            c->want = (size_t)c->buf[0] + 2;
            c->have = 0;
            c->state = SOCKS_REQ_ADDR;
            break;
        case SOCKS_REQ_ADDR: {
            unsigned short port;
            size_t address_len;

            port = (unsigned short)((c->buf[c->want - 2] << 8) |
                                    c->buf[c->want - 1]);
            if (c->atyp == 3) {
                address_len = c->want - 2;
                for (size_t i = 0; i < address_len; i++) {
                    unsigned char ch = c->buf[i];

                    if (ch <= 0x20 || ch >= 0x7F)
                        goto bad_request;
                }
                memcpy(c->host, c->buf, address_len);
                c->host[address_len] = '\0';
            } else {
                int family = c->atyp == 1 ? AF_INET : AF_INET6;

                c->want -= 2;
                if (inet_ntop(family, c->buf, c->host,
                              (socklen_t)sizeof(c->host)) == NULL)
                    goto bad_request;
            }
            if (port == 0)
                goto bad_request;
            c->port = port;
            if (InterlockedCompareExchange(&m->prefer_ipv6, 0, 0) != 0) {
                char v6[INET6_ADDRSTRLEN];

                if (socks_ipv6_target(c->host, v6, sizeof(v6)))
                    snprintf(c->host, sizeof(c->host), "%s", v6);
            }
            c->state = SOCKS_WAIT;
            c->pending = 1;
            c->result = 0;
            if (InterlockedCompareExchange(&m->socks_retiring, 0, 0) != 0) {
                c->pending = 0;
                socks_send_reply(c->socket, 5);
                return -1;
            }
            if (!admit_channel(m)) {
                c->pending = 0;
                /* 0x03 = network unreachable: browsers back off instead of
                   re-dialling this hop in a tight loop. Refusing here (rather
                   than after the channel opens) keeps the server from ever
                   seeing the connection. */
                socks_send_reply(c->socket, 3);
                return -1;
            }
            if (InterlockedCompareExchange(&m->active, 0, 0) >=
                PF_FORWARD_CONNECTIONS) {
                /* Capacity, not rate: give the token straight back. */
                c->pending = 0;
                admit_refund(m);
                socks_send_reply(c->socket, 3);
                return -1;
            }
            if (pf_ssh_direct_open(m->ssh, c->host, c->port, c) != 0) {
                c->pending = 0;
                /* No channel was requested, so return the token immediately. */
                admit_refund(m);
                socks_send_reply(c->socket, 5);
                return -1;
            }
            return 1;
        bad_request:
            socks_send_reply(c->socket, 1);
            return -1;
        }
        default:
            return -1;
        }
    }
}

/* Session thread: publish the opened channel or fail the waiting client. The
   socket becomes IOCP-owned only on success; otherwise the SOCKS thread still
   owns it and replies with a failure. */
static void socks_complete(pf_forward_manager *m, const pf_ssh_event *event)
{
    socks_conn *c = event->token;
    channel_relay *relay;

    if (c == NULL)
        return;
    if (event->channel != NULL &&
        InterlockedCompareExchange(&m->active, 0, 0) < PF_FORWARD_CONNECTIONS) {
        relay = calloc(1, sizeof(*relay));
        if (relay != NULL) {
            relay->channel = event->channel;
            relay->relay = pf_relay_create(m->wake);
            /* The success reply must precede any relayed byte, and the SOCKS
               thread does not touch a pending socket, so send it here before
               the IOCP worker takes ownership. */
            if (relay->relay != NULL)
                socks_send_reply(c->socket, 0);
            if (relay->relay != NULL &&
                pf_iocp_attach(m->iocp, relay->relay, c->socket) == 0) {
                relay->last_activity_ms = GetTickCount64();
                slot_attach(m, relay,
                            (int)InterlockedCompareExchange(&m->socks_slot, 0, 0));
                relay->next = m->channels;
                m->channels = relay;
                InterlockedIncrement(&m->active);
                InterlockedExchange(&c->result, 1);
                return;
            }
            if (relay->relay != NULL) {
                /* Success was already sent; a second reply would corrupt
                   the stream, so just drop the client. */
                closesocket(c->socket);
                InterlockedExchange(&c->result, 1);
                pf_relay_release(relay->relay);
                free(relay);
                pf_ssh_channel_free(event->channel);
                admit_refund(m);
                return;
            }
            free(relay);
        }
        pf_ssh_channel_free(event->channel);
    } else if (event->channel != NULL) {
        pf_ssh_channel_free(event->channel);
    }
    /* No wake event: the SOCKS loop polls pending results at a short cadence
       while any client waits, so a missed signal cannot strand a client.
       No relay was registered, so the rate token goes back: repeated open
       failures must not permanently starve the bucket. */
    admit_refund(m);
    InterlockedExchange(&c->result, -1);
}

static void socks_ext_unlink(pf_forward_manager *m, socks_conn *c)
{
    socks_conn **link;

    EnterCriticalSection(&m->ext_lock);
    link = &m->ext_conns;
    while (*link != NULL && *link != c)
        link = &(*link)->next;
    if (*link == c)
        *link = c->next;
    LeaveCriticalSection(&m->ext_lock);
}

/* Session thread: completes a channel requested by the standalone SOCKS5
   server. The server worker is gone, so this owns the socket either way. */
static void socks_ext_complete(pf_forward_manager *m,
                               const pf_ssh_event *event)
{
    socks_conn *c = event->token;
    int replied = 0;

    if (c == NULL)
        return;
    socks_ext_unlink(m, c);

    if (event->channel != NULL &&
        InterlockedCompareExchange(&m->active, 0, 0) < PF_FORWARD_CONNECTIONS) {
        channel_relay *relay = calloc(1, sizeof(*relay));

        if (relay != NULL) {
            relay->channel = event->channel;
            relay->relay = pf_relay_create(m->wake);
            /* The success reply must precede any relayed byte. */
            if (relay->relay != NULL) {
                socks_send_reply(c->socket, 0);
                replied = 1;
            }
            if (relay->relay != NULL &&
                pf_iocp_attach(m->iocp, relay->relay, c->socket) == 0) {
                relay->ext = 1;
                relay->last_activity_ms = GetTickCount64();
                slot_attach(m, relay,
                            (int)InterlockedCompareExchange(&m->socks_slot, 0, 0));
                relay->next = m->channels;
                m->channels = relay;
                InterlockedIncrement(&m->active);
                InterlockedIncrement(&m->ext_active);
                free(c);
                return;
            }
            pf_relay_release(relay->relay);
            free(relay);
        }
        pf_ssh_channel_free(event->channel);
    } else if (event->channel != NULL) {
        pf_ssh_channel_free(event->channel);
    }

    if (!replied)
        socks_send_reply(c->socket, 5);
    closesocket(c->socket);
    admit_refund(m);
    free(c);
}

/* 1 = allow one new direct-tcpip channel, 0 = refuse (caller drops the
   client with a transient failure reply). The SOCKS and local listener
   threads both call this, hence the lock. */
static int admit_channel(pf_forward_manager *m)
{
    ULONGLONG now = GetTickCount64();
    LONGLONG elapsed;
    LONGLONG refill;
    int allowed;

    EnterCriticalSection(&m->admit_lock);
    elapsed = (LONGLONG)(now - m->admit_refill_ms);
    if (elapsed > 0) {
        refill = elapsed / PF_ADMIT_INTERVAL_MS;
        if (refill > 0) {
            LONG tokens = m->admit_tokens + (LONG)refill;

            if (tokens > PF_ADMIT_BURST)
                tokens = PF_ADMIT_BURST;
            m->admit_tokens = tokens;
            m->admit_refill_ms += (ULONGLONG)refill * PF_ADMIT_INTERVAL_MS;
        }
    }
    allowed = m->admit_tokens > 0;
    if (allowed) {
        m->admit_tokens--;
    } else {
        m->admit_rejected++;
        if (now - m->admit_log_ms >= PF_ADMIT_LOG_MS) {
            m->admit_log_ms = now;
            pf_log_write(PF_LOG_WARN,
                         "转发连接过于频繁，已暂时拒绝新连接（累计拒绝 %u 个）",
                         m->admit_rejected);
        }
    }
    LeaveCriticalSection(&m->admit_lock);
    return allowed;
}

/* A refused local-forward accept consumes no channel: hand the token back so
   a burst of local connections cannot starve the SOCKS side. */
static void admit_refund(pf_forward_manager *m)
{
    EnterCriticalSection(&m->admit_lock);
    if (m->admit_tokens < PF_ADMIT_BURST)
        m->admit_tokens++;
    LeaveCriticalSection(&m->admit_lock);
}

int pf_forward_socks_attach(pf_forward_manager *m, SOCKET socket,
                            const char *host, unsigned short port)
{
    socks_conn *c;

    if (m == NULL || socket == INVALID_SOCKET || host == NULL ||
        host[0] == '\0' || strlen(host) >= 256 || port == 0)
        return -1;

    c = calloc(1, sizeof(*c));
    if (c == NULL)
        return -1;
    c->token.kind = DIRECT_TOKEN_SOCKS_EXT;
    c->socket = socket;
    snprintf(c->host, sizeof(c->host), "%s", host);
    if (InterlockedCompareExchange(&m->prefer_ipv6, 0, 0) != 0) {
        char v6[INET6_ADDRSTRLEN];

        if (socks_ipv6_target(c->host, v6, sizeof(v6)))
            snprintf(c->host, sizeof(c->host), "%s", v6);
    }
    c->port = port;
    c->state = SOCKS_WAIT;
    c->pending = 1;

    /* The lock covers pf_ssh_direct_open() so pf_forward_stop() cannot free
       the session between the check and the enqueue. */
    EnterCriticalSection(&m->ext_lock);
    if (m->ext_stopping || m->ssh == NULL ||
        InterlockedCompareExchange(&m->socks_retiring, 0, 0)) {
        LeaveCriticalSection(&m->ext_lock);
        free(c);
        return -1;
    }
    if (!admit_channel(m)) {
        LeaveCriticalSection(&m->ext_lock);
        free(c);
        return -1;
    }
    c->next = m->ext_conns;
    m->ext_conns = c;
    if (pf_ssh_direct_open(m->ssh, c->host, port, c) != 0) {
        m->ext_conns = c->next;
        LeaveCriticalSection(&m->ext_lock);
        admit_refund(m);
        free(c);
        return -1;
    }
    LeaveCriticalSection(&m->ext_lock);
    return 0;
}

void pf_forward_set_prefer_ipv6(pf_forward_manager *m, int enable)
{
    if (m == NULL)
        return;
    InterlockedExchange(&m->prefer_ipv6, enable ? 1 : 0);
}

static void admit_init(pf_forward_manager *m)
{
    m->admit_tokens = PF_ADMIT_BURST;
    m->admit_refill_ms = GetTickCount64();
    m->admit_log_ms = GetTickCount64();
    m->admit_rejected = 0;
    m->idle_log_ms = GetTickCount64();
    m->idle_closed = 0;
}

static unsigned __stdcall socks_thread(void *opaque)
{
    pf_forward_manager *m = opaque;

    for (;;) {
        fd_set readable;
        struct timeval tv;
        socks_conn *c, **link;
        int pending = 0;
        int ready;

        if (WaitForSingleObject(m->socks_stop, 0) == WAIT_OBJECT_0)
            break;
        FD_ZERO(&readable);
        FD_SET(m->socks_listener, &readable);
        for (c = m->socks_conns; c != NULL; c = c->next) {
            if (c->pending)
                pending = 1;
            else
                FD_SET(c->socket, &readable);
        }
        tv.tv_sec = 0;
        tv.tv_usec = pending ? 5000 : 50000;
        ready = select(0, &readable, NULL, NULL, &tv);
        if (ready == SOCKET_ERROR && WSAGetLastError() != WSAEINTR)
            break;
        if (ready > 0 && FD_ISSET(m->socks_listener, &readable)) {
            for (;;) {
                u_long mode = 1;
                SOCKET s = accept(m->socks_listener, NULL, NULL);

                if (s == INVALID_SOCKET)
                    break;
                if (m->socks_count >= PF_SOCKS_CONNECTIONS) {
                    closesocket(s);
                    continue;
                }
                ioctlsocket(s, FIONBIO, &mode);
                c = calloc(1, sizeof(*c));
                if (c == NULL) {
                    closesocket(s);
                    continue;
                }
                c->token.kind = DIRECT_TOKEN_SOCKS;
                c->socket = s;
                c->state = SOCKS_GREET_HEADER;
                c->want = 2;
                c->deadline = GetTickCount();
                c->next = m->socks_conns;
                m->socks_conns = c;
                m->socks_count++;
            }
        }
        link = &m->socks_conns;
        while (*link != NULL) {
            int drop = 0;

            c = *link;
            if (c->pending) {
                LONG result = InterlockedCompareExchange(&c->result, 0, 0);

                if (result == 0) {
                    /* The SSH deadline guarantees a result; keep waiting. */
                    link = &c->next;
                    continue;
                }
                /* Success: socket and reply already belong to IOCP. */
                if (result < 0) {
                    socks_send_reply(c->socket, 5);
                    closesocket(c->socket);
                }
                drop = 1;
            } else if (ready > 0 && FD_ISSET(c->socket, &readable)) {
                int rc = socks_advance(m, c);

                if (rc < 0)
                    drop = 1;
            }
            if (!drop && !c->pending &&
                GetTickCount() - c->deadline > PF_SOCKS_HANDSHAKE_MS)
                drop = 1;
            if (drop) {
                *link = c->next;
                if (!c->pending)
                    closesocket(c->socket);
                free(c);
                m->socks_count--;
            } else {
                link = &c->next;
            }
        }
    }
    return 0;
}

static void socks_listener_close(pf_forward_manager *m)
{
    if (m->socks_listener != INVALID_SOCKET) {
        closesocket(m->socks_listener);
        m->socks_listener = INVALID_SOCKET;
    }
}

/* The SOCKS thread is joined before this call. A timed-out cancellation may
   still own tokens: retain those entries until a result is published or the
   SSH thread is joined during final shutdown. */
static void socks_conns_free(pf_forward_manager *m)
{
    socks_conn **link = &m->socks_conns;

    while (*link != NULL) {
        socks_conn *c = *link;
        LONG result = InterlockedCompareExchange(&c->result, 0, 0);

        if (c->pending && result == 0) {
            link = &c->next;
            continue;
        }
        *link = c->next;
        if (result <= 0)
            closesocket(c->socket);
        free(c);
        m->socks_count--;
    }
}

/* After pf_ssh_stop() every pending direct-open token has been delivered, so
   anything still on the external list was never completed. */
static void ext_conns_free(pf_forward_manager *m)
{
    socks_conn *c;

    EnterCriticalSection(&m->ext_lock);
    c = m->ext_conns;
    m->ext_conns = NULL;
    LeaveCriticalSection(&m->ext_lock);
    while (c != NULL) {
        socks_conn *next = c->next;

        closesocket(c->socket);
        free(c);
        c = next;
    }
}

static SOCKET socks_listen(const char *bind_addr, unsigned short port)
{
    struct sockaddr_in address;
    u_long mode = 1;
    SOCKET s;

    if (port == 0)
        return INVALID_SOCKET;
    s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET)
        return INVALID_SOCKET;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    if (inet_pton(AF_INET, bind_addr, &address.sin_addr) != 1 ||
        bind(s, (struct sockaddr *)&address, sizeof(address)) != 0 ||
        listen(s, 64) != 0 ||
        ioctlsocket(s, FIONBIO, &mode) != 0) {
        closesocket(s);
        return INVALID_SOCKET;
    }
    return s;
}

/* ------------------------------------------------------------------ */
/* local -> remote                                                    */
/* ------------------------------------------------------------------ */

/* Loopback-only by design: a local forward must not expose the machine on a
   LAN interface unless that was explicitly configured (it is not). */
static SOCKET local_listen(unsigned short port)
{
    struct sockaddr_in address;
    u_long mode = 1;
    SOCKET s;

    if (port == 0)
        return INVALID_SOCKET;
    s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET)
        return INVALID_SOCKET;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(s, (struct sockaddr *)&address, sizeof(address)) != 0 ||
        listen(s, 64) != 0 ||
        ioctlsocket(s, FIONBIO, &mode) != 0) {
        closesocket(s);
        return INVALID_SOCKET;
    }
    return s;
}

/* Session thread: publish the opened direct-tcpip channel on the accepted
   socket. No negotiation reply is needed, unlike SOCKS. */
static void local_complete(pf_forward_manager *m, const pf_ssh_event *event)
{
    local_conn *c = event->token;
    channel_relay *relay;

    if (c == NULL)
        return;
    if (event->channel != NULL &&
        InterlockedCompareExchange(&m->active, 0, 0) < PF_FORWARD_CONNECTIONS) {
        relay = calloc(1, sizeof(*relay));
        if (relay != NULL) {
            relay->channel = event->channel;
            relay->relay = pf_relay_create(m->wake);
            if (relay->relay != NULL &&
                pf_iocp_attach(m->iocp, relay->relay, c->socket) == 0) {
                relay->last_activity_ms = GetTickCount64();
                slot_attach(m, relay, c->slot);
                relay->next = m->channels;
                m->channels = relay;
                InterlockedIncrement(&m->active);
                InterlockedExchange(&c->result, 1);
                return;
            }
            if (relay->relay != NULL) {
                /* The socket is closed here; tell the listener thread it no
                   longer owns it so it must not close it again. */
                closesocket(c->socket);
                InterlockedExchange(&c->result, 1);
                pf_relay_release(relay->relay);
                free(relay);
                pf_ssh_channel_free(event->channel);
                admit_refund(m);
                return;
            }
            free(relay);
        }
        pf_ssh_channel_free(event->channel);
    } else if (event->channel != NULL) {
        pf_ssh_channel_free(event->channel);
    }
    /* Failure or cancellation: the listener thread still owns the socket, and no
       relay was registered, so return the rate token. */
    admit_refund(m);
    InterlockedExchange(&c->result, -1);
}

/* 1 = queued, 0 = retry later (session not ready / queue full), -1 = drop. */
static int local_submit(pf_forward_manager *m, local_conn *c)
{
    char host[sizeof(m->slots[0].rule.target_host)];
    unsigned short port = 0;
    int ok = 0;

    EnterCriticalSection(&m->rules_lock);
    if (c->slot >= 0 && (unsigned)c->slot < m->count) {
        const forward_slot *slot = &m->slots[c->slot];

        if (slot->enabled && slot->rule.kind == PF_RULE_LOCAL &&
            slot->rule.remote_port != 0 && slot->rule.target_host[0] != '\0') {
            snprintf(host, sizeof(host), "%s", slot->rule.target_host);
            port = slot->rule.remote_port;
            ok = 1;
        }
    }
    LeaveCriticalSection(&m->rules_lock);
    if (!ok)
        return -1;
    if (InterlockedCompareExchange(&m->local_retiring, 0, 0) != 0)
        return 0;
    if (pf_ssh_direct_open(m->ssh, host, port, c) != 0)
        return 0;
    c->pending = 1;
    return 1;
}

static unsigned __stdcall local_thread(void *opaque)
{
    pf_forward_manager *m = opaque;

    for (;;) {
        fd_set readable;
        struct timeval tv;
        int ready;
        int pending = 0;
        local_conn **link;

        if (WaitForSingleObject(m->local_stop, 0) == WAIT_OBJECT_0)
            break;
        FD_ZERO(&readable);
        for (unsigned i = 0; i < m->local_listener_count; i++) {
            FD_SET(m->local_listeners[i].socket, &readable);
        }
        for (local_conn *c = m->local_conns; c != NULL; c = c->next) {
            if (c->pending)
                pending = 1;
        }
        tv.tv_sec = 0;
        tv.tv_usec = pending ? 5000 : 50000;
        ready = select(0, &readable, NULL, NULL, &tv);
        if (ready == SOCKET_ERROR && WSAGetLastError() != WSAEINTR)
            break;

        if (ready > 0) {
            for (unsigned i = 0; i < m->local_listener_count; i++) {
                if (!FD_ISSET(m->local_listeners[i].socket, &readable))
                    continue;
                for (;;) {
                    u_long mode = 1;
                    SOCKET s = accept(m->local_listeners[i].socket, NULL, NULL);
                    local_conn *c;

                    if (s == INVALID_SOCKET)
                        break;
                    if (m->local_count >= PF_LOCAL_CONNECTIONS) {
                        closesocket(s);
                        continue;
                    }
                    /* Refuse before asking for a channel: a client that never
                       becomes a relay must not cost the server anything. */
                    if (!admit_channel(m)) {
                        closesocket(s);
                        continue;
                    }
                    if (InterlockedCompareExchange(&m->active, 0, 0) >=
                        PF_FORWARD_CONNECTIONS) {
                        /* Capacity, not rate: give the token straight back. */
                        admit_refund(m);
                        closesocket(s);
                        continue;
                    }
                    ioctlsocket(s, FIONBIO, &mode);
                    c = calloc(1, sizeof(*c));
                    if (c == NULL) {
                        closesocket(s);
                        admit_refund(m);
                        continue;
                    }
                    c->token.kind = DIRECT_TOKEN_LOCAL;
                    c->socket = s;
                    c->slot = m->local_listeners[i].slot;
                    c->deadline = GetTickCount() + PF_LOCAL_CONNECT_WAIT_MS;
                    c->next = m->local_conns;
                    m->local_conns = c;
                    m->local_count++;
                }
            }
        }

        link = &m->local_conns;
        while (*link != NULL) {
            local_conn *c = *link;
            int rc;

            if (c->pending) {
                LONG result = InterlockedCompareExchange(&c->result, 0, 0);

                if (result == 0) {
                    link = &c->next;
                    continue;
                }
                *link = c->next;
                if (result < 0)
                    closesocket(c->socket);
                free(c);
                m->local_count--;
                continue;
            }
            rc = local_submit(m, c);
            if (rc < 0 ||
                (rc == 0 &&
                 (DWORD)(GetTickCount() - c->deadline) < 0x80000000u)) {
                /* The client never became a channel: hand the token back. */
                *link = c->next;
                closesocket(c->socket);
                admit_refund(m);
                free(c);
                m->local_count--;
                continue;
            }
            link = &c->next;
        }
    }
    return 0;
}

static void local_listeners_close(pf_forward_manager *m)
{
    for (unsigned i = 0; i < m->local_listener_count; i++) {
        if (m->local_listeners[i].socket != INVALID_SOCKET)
            closesocket(m->local_listeners[i].socket);
        m->local_listeners[i].socket = INVALID_SOCKET;
    }
    m->local_listener_count = 0;
}

/* The local thread is joined before this call. As with SOCKS, a token whose
   cancellation timed out is retained until pf_ssh_stop() completes it. */
static void local_conns_free(pf_forward_manager *m)
{
    local_conn **link = &m->local_conns;

    while (*link != NULL) {
        local_conn *c = *link;
        LONG result = InterlockedCompareExchange(&c->result, 0, 0);

        if (c->pending && result == 0) {
            link = &c->next;
            continue;
        }
        *link = c->next;
        if (result <= 0)
            closesocket(c->socket);
        free(c);
        m->local_count--;
    }
}

/* Binds listeners for every enabled local row and starts the accept thread. */
static int local_listener_start(pf_forward_manager *m,
                                const pf_forward_rule *rules, unsigned count)
{
    m->local_listener_count = 0;
    for (unsigned i = 0; i < count; i++) {
        SOCKET s;
        unsigned short port = rules[i].rule.local_port;

        if (rules[i].rule.kind != PF_RULE_LOCAL || !rules[i].enabled)
            continue;
        s = local_listen(port);
        if (s == INVALID_SOCKET) {
            pf_log_write(PF_LOG_ERROR,
                         "local forward: bind 127.0.0.1:%u failed (error %d)",
                         (unsigned)port, WSAGetLastError());
            local_listeners_close(m);
            return -1;
        }
        m->local_listeners[m->local_listener_count].socket = s;
        m->local_listeners[m->local_listener_count].slot = (int)i;
        m->local_listeners[m->local_listener_count].port = port;
        m->local_listener_count++;
        InterlockedExchange(&m->slots[i].bound, (LONG)port);
    }
    if (m->local_listener_count == 0)
        return 0;
    m->local_thread = (HANDLE)_beginthreadex(NULL, 0, local_thread, m, 0, NULL);
    if (m->local_thread == NULL) {
        local_listeners_close(m);
        for (unsigned i = 0; i < count; i++) {
            if (rules[i].rule.kind == PF_RULE_LOCAL)
                InterlockedExchange(&m->slots[i].bound, 0);
        }
        pf_log_write(PF_LOG_ERROR,
                     "local forward: cannot start listener thread");
        return -1;
    }
    for (unsigned i = 0; i < count; i++) {
        if (rules[i].rule.kind == PF_RULE_LOCAL && rules[i].enabled) {
            pf_log_write(PF_LOG_INFO,
                         "local forward: 127.0.0.1:%u -> %s:%u",
                         (unsigned)rules[i].rule.local_port,
                         rules[i].rule.target_host,
                         (unsigned)rules[i].rule.remote_port);
        }
    }
    return 0;
}

/* Stops the listener and every handshaking client, then lets the SSH thread
   cancel its in-flight direct opens before the client list is freed. */
static void local_listener_stop(pf_forward_manager *m)
{
    InterlockedExchange(&m->local_retiring, 1);
    if (m->local_thread != NULL) {
        SetEvent(m->local_stop);
        WaitForSingleObject(m->local_thread, INFINITE);
        CloseHandle(m->local_thread);
        m->local_thread = NULL;
    }
    ResetEvent(m->local_stop);
    local_listeners_close(m);
    if (m->ssh != NULL && m->local_count > 0 &&
        pf_ssh_cancel_direct(m->ssh, 5000) != 0)
        pf_log_write(PF_LOG_WARN,
                     "local forward: in-flight direct opens did not cancel in time");
    local_conns_free(m);
    for (unsigned i = 0; i < m->count; i++) {
        if (m->slots[i].rule.kind == PF_RULE_LOCAL)
            InterlockedExchange(&m->slots[i].bound, 0);
    }
    InterlockedExchange(&m->local_retiring, 0);
}

static void session_closing(void *opaque)
{
    pf_forward_manager *m = opaque;
    channel_relay *c = m->channels;

    m->channels = NULL;
    while (c != NULL) {
        channel_relay *next = c->next;
        dispose_channel(m, c, 1);
        c = next;
    }
    for (unsigned i = 0; i < m->count; i++)
        InterlockedExchange(&m->slots[i].bound, 0);
}

/* How long this relay may sit byte-idle before session_tick() reclaims it.
   A channel that never carried a byte is browser speculation; one that did
   may be a tunnel the user is deliberately holding open. */
static ULONGLONG relay_idle_limit(const channel_relay *c)
{
    return c->moved != 0 ? PF_IDLE_STALL_MS : PF_IDLE_TIMEOUT_MS;
}

static int pump_channel(pf_forward_manager *m, channel_relay *c)
{
    const void *readable;
    void *writable;
    size_t n;
    int rc;

    if (c->idle_expired &&
        (pf_relay_pending(c->relay, PF_RELAY_TO_SSH) != 0 ||
         pf_relay_pending(c->relay, PF_RELAY_TO_LOCAL) != 0)) {
        /* Bytes were queued between session_tick()'s idle decision and this
           pump, so the relay woke up after all: cancel the reclaim rather
           than discard a response that just started. */
        c->idle_expired = 0;
        c->last_activity_ms = GetTickCount64();
    }

    /* The idle reclaim only fires on a relay that carried nothing lately (no
       bytes moved and both queues empty), so aborting the local socket here
       cannot discard payload. */
    if (pf_relay_error(c->relay) || c->aborting || c->idle_expired) {
        /* A nonblocking close may return SSH_AGAIN. Keep the channel on the
           session thread until CLOSE is actually written; freeing it early
           leaves the peer waiting for a channel that never ends. */
        c->aborting = 1;
        pf_relay_abort(c->relay, -1);
        if (c->closing_since == 0)
            c->closing_since = GetTickCount64();
        rc = ssh_channel_close(c->channel);
        if (rc == SSH_OK || rc == SSH_ERROR ||
            GetTickCount64() - c->closing_since > 5000)
            return 1;
        return 0;
    }
    if (!pf_relay_is_connected(c->relay))
        return 0;
    for (unsigned budget = 0; budget < 16; budget++) {
        n = pf_relay_peek(c->relay, PF_RELAY_TO_SSH, &readable);
        if (n == 0)
            break;
        rc = ssh_channel_write(c->channel, readable, (uint32_t)n);
        if (rc == SSH_ERROR)
            return -1;
        if (rc <= 0)
            break;
        pf_relay_consume(c->relay, PF_RELAY_TO_SSH, (size_t)rc);
        c->moved += (size_t)rc;
        slot_add_stats(m, c, 1, (size_t)rc);
    }
    /*
     * New connections start paused until their local endpoint is up: data
     * already queued for a refused target must not open a channel to a
     * target that is accepting but never reads. session_tick() resumes it once
     * the IOCP endpoint reports connected.
     */
    if (c->paused)
        return 0;
    if (!c->sent_eof && pf_relay_is_eof(c->relay, PF_RELAY_TO_SSH)) {
        rc = ssh_channel_send_eof(c->channel);
        if (rc == SSH_OK)
            c->sent_eof = 1;
        else if (rc != SSH_AGAIN)
            return -1;
    }
    if (!c->read_eof) {
        for (unsigned budget = 0; budget < 4; budget++) {
            n = pf_relay_reserve(c->relay, PF_RELAY_TO_LOCAL, &writable);
            if (n == 0)
                break;
            rc = ssh_channel_read_nonblocking(c->channel, writable, (uint32_t)n, 0);
            pf_relay_commit(c->relay, PF_RELAY_TO_LOCAL, rc > 0 ? (size_t)rc : 0);
            if (rc > 0) {
                c->moved += (size_t)rc;
                slot_add_stats(m, c, 0, (size_t)rc);
            }
            if (rc == SSH_ERROR)
                return -1;
            if (rc <= 0)
                break;
        }
        if (ssh_channel_is_eof(c->channel) && ssh_channel_poll(c->channel, 0) <= 0) {
            c->read_eof = 1;
            pf_relay_eof(c->relay, PF_RELAY_TO_LOCAL);
        }
    }
    if (c->sent_eof && c->read_eof &&
        (pf_relay_is_eof(c->relay, PF_RELAY_TO_LOCAL) ||
         (c->read_eof && pf_relay_error(c->relay)))) {
        if (c->closing_since == 0)
            c->closing_since = GetTickCount64();
        rc = ssh_channel_close(c->channel);
        if (rc == SSH_OK)
            return 1;
        if (rc != SSH_AGAIN || GetTickCount64() - c->closing_since > 5000)
            return -1;
    }
    return 0;
}

static int session_tick(void *opaque)
{
    pf_forward_manager *m = opaque;
    channel_relay **link = &m->channels;
    int live = 0;

    while (*link != NULL) {
        channel_relay *c = *link;
        int rc;

        if (c->slot >= 0 &&
            c->revoke != InterlockedCompareExchange(&m->slots[c->slot].revoke,
                                                    0, 0)) {
            /* The row was removed, disabled or redefined: drop its relays. */
            *link = c->next;
            dispose_channel(m, c, 1);
            continue;
        }
        /* Byte counters are the only reliable liveness signal here: a browser
           that pre-connects through SOCKS and then goes quiet holds an SSH
           channel plus a server-side socket for as long as it lives. Reclaim
           those quickly. Channels that carried traffic and then fell silent
           may be a tunnel the user is deliberately holding (an interactive
           session, a database console), so they only expire after a long
           stall. */
        if (c->moved != c->moved_seen ||
            pf_relay_pending(c->relay, PF_RELAY_TO_SSH) != 0 ||
            pf_relay_pending(c->relay, PF_RELAY_TO_LOCAL) != 0) {
            /* Queued bytes count as activity: a relay that is merely
               backpressured (the peer is slow, not gone) must not be
               reclaimed. TCP keepalive covers a peer that stopped reading
               and died. */
            c->moved_seen = c->moved;
            c->last_activity_ms = GetTickCount64();
        } else if (!c->aborting && !c->idle_expired &&
                   GetTickCount64() - c->last_activity_ms > relay_idle_limit(c)) {
            ULONGLONG now = GetTickCount64();

            /* Ask for a clean SSH close instead of freeing the channel here:
               a hard free can leave the server-side channel and its socket
               dangling until sshd's own timeout, which is exactly the
               accumulation this reclaim exists to prevent. pump_channel()
               finishes the close below and reaps the relay. */
            c->idle_expired = 1;
            m->idle_closed++;
            if (now - m->idle_log_ms >= PF_ADMIT_LOG_MS) {
                m->idle_log_ms = now;
                pf_log_write(PF_LOG_INFO,
                             "回收空闲转发连接（累计 %u 个），避免占用服务器连接",
                             m->idle_closed);
            }
        }
        if (c->paused && pf_relay_is_connected(c->relay)) {
            pf_relay_connected(c->relay);
            c->paused = 0;
        }
        rc = pump_channel(m, c);
        if (rc != 0) {
            *link = c->next;
            dispose_channel(m, c, rc < 0);
        } else {
            link = &c->next;
            live++;
        }
    }
    if (m->channels == NULL)
        return 0;
    return live;
}

static void session_event(const pf_ssh_event *event, void *opaque)
{
    pf_forward_manager *m = opaque;
    channel_relay *c;
    unsigned slot = PF_NO_SLOT;
    unsigned short local_port = 0;
    int enabled = 0;

    if (event->type == PF_SSH_EV_DIRECT) {
        direct_token *token = event->token;

        if (token != NULL && token->kind == DIRECT_TOKEN_LOCAL)
            local_complete(m, event);
        else if (token != NULL && token->kind == DIRECT_TOKEN_SOCKS_EXT)
            socks_ext_complete(m, event);
        else
            socks_complete(m, event);
        return;
    }
    if (event->type == PF_SSH_EV_FORWARD_BOUND) {
        EnterCriticalSection(&m->rules_lock);
        if (event->rule < m->forward_count)
            slot = m->forward_index[event->rule];
        LeaveCriticalSection(&m->rules_lock);
        if (slot != PF_NO_SLOT)
            InterlockedExchange(&m->slots[slot].bound, (LONG)event->port);
        return;
    }
    if (event->type != PF_SSH_EV_CHANNEL)
        return;
    /* pf_ssh_start starts its thread immediately. Publish manager handles
       before a channel callback is allowed to allocate a socket endpoint. */
    WaitForSingleObject(m->initialized, INFINITE);
    EnterCriticalSection(&m->rules_lock);
    if (event->rule < m->forward_count) {
        slot = m->forward_index[event->rule];
        local_port = m->slots[slot].rule.local_port;
        enabled = m->slots[slot].enabled;
    }
    LeaveCriticalSection(&m->rules_lock);
    if (slot == PF_NO_SLOT || !enabled ||
        InterlockedCompareExchange(&m->active, 0, 0) >= PF_FORWARD_CONNECTIONS) {
        pf_ssh_channel_free(event->channel);
        return;
    }
    c = calloc(1, sizeof(*c));
    if (c == NULL) {
        pf_ssh_channel_free(event->channel);
        return;
    }
    c->channel = event->channel;
    c->paused = 1;
    c->last_activity_ms = GetTickCount64();
    c->relay = pf_relay_create(m->wake);
    if (c->relay == NULL ||
        pf_iocp_connect(m->iocp, c->relay, local_port, 10000) != 0) {
        pf_relay_release(c->relay);
        pf_ssh_channel_free(c->channel);
        free(c);
        return;
    }
    slot_attach(m, c, (int)slot);
    c->next = m->channels;
    m->channels = c;
    InterlockedIncrement(&m->active);
}

static int validate_rules(const pf_rule *rules, unsigned count)
{
    int socks = 0;

    if (count > PF_CONFIG_MAX_RULES || (count != 0 && rules == NULL))
        return -1;
    for (unsigned i = 0; i < count; i++) {
        int client_listener = 1;

        if (rules[i].kind == PF_RULE_SOCKS) {
            if (socks || rules[i].local_port == 0)
                return -1;
            socks = 1;
        } else if (rules[i].kind == PF_RULE_FORWARD) {
            /* remote_port 0 asks the server for an ephemeral listener. */
            if (rules[i].local_port == 0)
                return -1;
            client_listener = 0;
        } else if (rules[i].kind == PF_RULE_LOCAL) {
            if (rules[i].remote_port == 0 || rules[i].local_port == 0 ||
                rules[i].target_host[0] == '\0')
                return -1;
            for (const char *p = rules[i].target_host; *p != '\0'; p++) {
                if ((unsigned char)*p < 0x21 || (unsigned char)*p == 0x7F)
                    return -1;
            }
        } else {
            return -1;
        }
        for (unsigned j = 0; j < i; j++) {
            int j_client = rules[j].kind != PF_RULE_FORWARD;

            if (!client_listener && !j_client &&
                rules[i].remote_port != 0 &&
                rules[i].remote_port == rules[j].remote_port)
                return -1;
            /* Local listeners and SOCKS share the client machine's ports. */
            if (client_listener && j_client &&
                rules[i].local_port == rules[j].local_port)
                return -1;
        }
    }
    return 0;
}

/* Enabled forward rows become the SSH table, in row order. */
static void build_table(const pf_forward_rule *rules, unsigned count,
                        const char *remote_bind, pf_ssh_forward *forwards,
                        unsigned *forward_count, unsigned *forward_index,
                        unsigned *socks_slot)
{
    *forward_count = 0;
    *socks_slot = PF_NO_SLOT;
    for (unsigned i = 0; i < count; i++) {
        if (rules[i].rule.kind == PF_RULE_SOCKS) {
            *socks_slot = i;
            continue;
        }
        if (rules[i].rule.kind != PF_RULE_FORWARD || !rules[i].enabled)
            continue;
        memset(&forwards[*forward_count], 0, sizeof(forwards[*forward_count]));
        strcpy(forwards[*forward_count].address, remote_bind);
        forwards[*forward_count].port = rules[i].rule.remote_port;
        forward_index[*forward_count] = i;
        (*forward_count)++;
    }
}

int pf_forward_start(pf_forward_manager **out, const pf_ssh_options *options,
                     const pf_rule *rules, unsigned count,
                     const char *remote_bind, const char *socks_bind)
{
    pf_forward_manager *m;
    pf_ssh_callbacks callbacks = {0};
    pf_ssh_forward forwards[PF_CONFIG_MAX_RULES];
    pf_forward_rule initial[PF_CONFIG_MAX_RULES];
    unsigned forward_count = 0;
    unsigned socks_slot = PF_NO_SLOT;
    unsigned socks_port = 0;

    if (out == NULL)
        return -1;
    *out = NULL;
    if (options == NULL || remote_bind == NULL)
        return -1;
    if (socks_bind == NULL)
        socks_bind = "127.0.0.1";
    if (strlen(remote_bind) >= 64 || strlen(socks_bind) >= 64 ||
        validate_rules(rules, count) != 0)
        return -1;

    for (unsigned i = 0; i < count; i++) {
        initial[i].rule = rules[i];
        initial[i].enabled = 1;
    }

    m = calloc(1, sizeof(*m));
    if (m == NULL)
        return -1;
    m->socks_listener = INVALID_SOCKET;
    InitializeCriticalSection(&m->rules_lock);
    InitializeCriticalSection(&m->admit_lock);
    InitializeCriticalSection(&m->ext_lock);
    admit_init(m);
    m->count = count;
    m->socks_slot = PF_NO_SLOT;
    snprintf(m->remote_bind, sizeof(m->remote_bind), "%s", remote_bind);
    snprintf(m->socks_bind, sizeof(m->socks_bind), "%s", socks_bind);
    build_table(initial, count, remote_bind, forwards, &forward_count,
                m->forward_index, &socks_slot);
    m->forward_count = forward_count;
    m->socks_slot = (LONG)socks_slot;

    for (unsigned i = 0; i < count; i++) {
        m->slots[i].rule = rules[i];
        m->slots[i].enabled = 1;
        if (rules[i].kind == PF_RULE_SOCKS) {
            socks_port = rules[i].local_port;
            m->slots[i].bound = (LONG)socks_port;
        }
    }

    m->initialized = CreateEventW(NULL, TRUE, FALSE, NULL);
    m->socks_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    m->local_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    /* pf_iocp_start() owns WSAStartup; the listener needs it first. */
    if (m->initialized == NULL || m->socks_stop == NULL ||
        m->local_stop == NULL || pf_iocp_start(&m->iocp) != 0)
        goto fail;
    if (socks_port != 0) {
        m->socks_listener = socks_listen(socks_bind, (unsigned short)socks_port);
        if (m->socks_listener == INVALID_SOCKET) {
            pf_log_write(PF_LOG_ERROR, "socks: bind %s:%u failed (error %d)",
                         socks_bind, socks_port, WSAGetLastError());
            goto fail;
        }
        m->socks_port = (LONG)socks_port;
        if (strcmp(socks_bind, "127.0.0.1") != 0)
            pf_log_write(PF_LOG_WARN,
                         "socks: listening on non-loopback address %s", socks_bind);
    }
    callbacks.on_event = session_event;
    callbacks.on_tick = session_tick;
    callbacks.on_session_closing = session_closing;
    if (pf_ssh_start(&m->ssh, options, &callbacks, m) != 0)
        goto fail;
    m->wake = pf_ssh_duplicate_wake(m->ssh);
    if (m->wake == NULL)
        goto fail;
    if (pf_ssh_set_forwards(m->ssh, forwards, m->forward_count) != 0)
        goto fail;
    SetEvent(m->initialized);
    if (m->socks_listener != INVALID_SOCKET) {
        m->socks_thread = (HANDLE)_beginthreadex(NULL, 0, socks_thread, m, 0,
                                                 NULL);
        if (m->socks_thread == NULL)
            goto fail;
    }
    if (local_listener_start(m, initial, count) != 0)
        goto fail;
    *out = m;
    return 0;
fail:
    if (m->initialized != NULL)
        SetEvent(m->initialized);
    pf_forward_stop(m);
    return -1;
}

void pf_forward_stop(pf_forward_manager *m)
{
    channel_relay *c;

    if (m == NULL)
        return;
    if (m->initialized != NULL)
        SetEvent(m->initialized);
    InterlockedExchange(&m->socks_retiring, 1);
    /* Refuse new external SOCKS5 hand-offs first: pf_ssh_stop() frees the
       session and pf_forward_socks_attach() holds this lock while enqueuing. */
    EnterCriticalSection(&m->ext_lock);
    m->ext_stopping = 1;
    LeaveCriticalSection(&m->ext_lock);
    /* Join the SOCKS thread first so it can never call into a freed pf_ssh.
       Its client list stays allocated: pf_ssh_stop() then delivers a result
       to every pending token, after which the list is freed here. */
    if (m->socks_thread != NULL) {
        SetEvent(m->socks_stop);
        WaitForSingleObject(m->socks_thread, INFINITE);
        CloseHandle(m->socks_thread);
        m->socks_thread = NULL;
    }
    socks_listener_close(m);
    InterlockedExchange(&m->socks_port, 0);
    /* Join the local listener before pf_ssh_stop() can free the session its
       direct-open requests point at. */
    InterlockedExchange(&m->local_retiring, 1);
    if (m->local_thread != NULL) {
        SetEvent(m->local_stop);
        WaitForSingleObject(m->local_thread, INFINITE);
        CloseHandle(m->local_thread);
        m->local_thread = NULL;
    }
    local_listeners_close(m);
    if (m->ssh != NULL)
        pf_ssh_stop(m->ssh);
    socks_conns_free(m);
    ext_conns_free(m);
    local_conns_free(m);
    if (m->iocp != NULL)
        pf_iocp_stop(m->iocp);
    c = m->channels;
    m->channels = NULL;
    while (c != NULL) {
        channel_relay *next = c->next;
        dispose_channel(m, c, 1);
        c = next;
    }
    if (m->wake != NULL)
        CloseHandle(m->wake);
    if (m->initialized != NULL)
        CloseHandle(m->initialized);
    if (m->socks_stop != NULL)
        CloseHandle(m->socks_stop);
    if (m->local_stop != NULL)
        CloseHandle(m->local_stop);
    DeleteCriticalSection(&m->rules_lock);
    DeleteCriticalSection(&m->admit_lock);
    DeleteCriticalSection(&m->ext_lock);
    free(m);
}

/* Replaces one rule's local target without touching the remote listener.
   Existing channels keep the target they were opened with. Full rule index
   (SOCKS rows are rejected). */
int pf_forward_set_rule(pf_forward_manager *m, unsigned rule,
                        unsigned short local_port)
{
    if (m == NULL || local_port == 0)
        return -1;
    EnterCriticalSection(&m->rules_lock);
    if (rule >= m->count ||
        m->slots[rule].rule.kind != PF_RULE_FORWARD) {
        LeaveCriticalSection(&m->rules_lock);
        return -1;
    }
    m->slots[rule].rule.local_port = local_port;
    LeaveCriticalSection(&m->rules_lock);
    return 0;
}

int pf_forward_get_rule(pf_forward_manager *m, unsigned index,
                        pf_forward_rule_status *out)
{
    if (m == NULL || out == NULL)
        return -1;
    memset(out, 0, sizeof(*out));

    EnterCriticalSection(&m->rules_lock);
    if (index >= m->count) {
        LeaveCriticalSection(&m->rules_lock);
        return -1;
    }
    out->enabled = m->slots[index].enabled;
    LeaveCriticalSection(&m->rules_lock);

    out->bound_port =
        (unsigned)InterlockedCompareExchange(&m->slots[index].bound, 0, 0);
    out->to_remote = (unsigned long long)InterlockedCompareExchange64(
        &m->slots[index].to_remote, 0, 0);
    out->to_local = (unsigned long long)InterlockedCompareExchange64(
        &m->slots[index].to_local, 0, 0);
    out->last_activity_ms = (unsigned long long)InterlockedCompareExchange64(
        &m->slots[index].last_activity, 0, 0);
    out->active = (unsigned)InterlockedCompareExchange(
        &m->slots[index].active, 0, 0);
    out->total = (unsigned)InterlockedCompareExchange(
        &m->slots[index].total, 0, 0);
    return 0;
}

int pf_forward_set_enabled(pf_forward_manager *m, unsigned index, int enabled)
{
    pf_forward_rule rows[PF_CONFIG_MAX_RULES];
    unsigned count;
    char remote_bind[64];
    char socks_bind[64];

    if (m == NULL)
        return -1;
    EnterCriticalSection(&m->rules_lock);
    if (index >= m->count) {
        LeaveCriticalSection(&m->rules_lock);
        return -1;
    }
    count = m->count;
    for (unsigned i = 0; i < count; i++) {
        rows[i].rule = m->slots[i].rule;
        rows[i].enabled = m->slots[i].enabled;
    }
    snprintf(remote_bind, sizeof(remote_bind), "%s", m->remote_bind);
    snprintf(socks_bind, sizeof(socks_bind), "%s", m->socks_bind);
    LeaveCriticalSection(&m->rules_lock);

    rows[index].enabled = enabled != 0;
    return pf_forward_apply_rules(m, rows, count, remote_bind, socks_bind);
}

static int validate_rows(const pf_forward_rule *rules, unsigned count)
{
    pf_rule plain[PF_CONFIG_MAX_RULES];

    memset(plain, 0, sizeof(plain));
    if (count > PF_CONFIG_MAX_RULES || (count != 0 && rules == NULL))
        return -1;
    for (unsigned i = 0; i < count; i++)
        plain[i] = rules[i].rule;
    return validate_rules(plain, count);
}

static int row_equals(const pf_forward_rule *rules, unsigned index,
                      const forward_slot *slot)
{
    return rules[index].rule.kind == slot->rule.kind &&
           rules[index].rule.remote_port == slot->rule.remote_port &&
           rules[index].rule.local_port == slot->rule.local_port &&
           strcmp(rules[index].rule.target_host, slot->rule.target_host) == 0 &&
           (rules[index].enabled != 0) == (slot->enabled != 0);
}

/* keep_bound is set when only the local target changed: the remote listener
   stays as it is and no BOUND event will arrive to restore the port. */
static void slot_reset(forward_slot *slot, int keep_bound)
{
    InterlockedIncrement(&slot->revoke);
    InterlockedIncrement(&slot->stats_epoch);
    InterlockedExchange(&slot->total, 0);
    InterlockedExchange64(&slot->to_remote, 0);
    InterlockedExchange64(&slot->to_local, 0);
    InterlockedExchange64(&slot->last_activity, 0);
    if (!keep_bound)
        InterlockedExchange(&slot->bound, 0);
}

/* Stops the listener and every handshaking client, then lets the SSH thread
   cancel its in-flight direct opens before the client list is freed. */
static void socks_listener_stop(pf_forward_manager *m)
{
    InterlockedExchange(&m->socks_retiring, 1);
    if (m->socks_thread != NULL) {
        SetEvent(m->socks_stop);
        WaitForSingleObject(m->socks_thread, INFINITE);
        CloseHandle(m->socks_thread);
        m->socks_thread = NULL;
    }
    ResetEvent(m->socks_stop);
    socks_listener_close(m);
    if (m->ssh != NULL && pf_ssh_cancel_direct(m->ssh, 5000) != 0)
        pf_log_write(PF_LOG_WARN,
                     "socks: in-flight direct opens did not cancel in time");
    socks_conns_free(m);
    InterlockedExchange(&m->socks_port, 0);
    if (m->socks_slot >= 0)
        InterlockedExchange(
            &m->slots[(unsigned)m->socks_slot].bound, 0);
    InterlockedExchange(&m->socks_retiring, 0);
}

int pf_forward_apply_rules(pf_forward_manager *m,
                           const pf_forward_rule *rules, unsigned count,
                           const char *remote_bind, const char *socks_bind)
{
    pf_ssh_forward forwards[PF_CONFIG_MAX_RULES];
    unsigned forward_index[PF_CONFIG_MAX_RULES];
    unsigned forward_count = 0;
    unsigned new_socks = PF_NO_SLOT;
    unsigned old_socks;
    unsigned old_count;
    unsigned old_forward_count;
    unsigned new_local_slots[PF_CONFIG_MAX_RULES];
    unsigned new_local_count = 0;
    int forward_changed;
    int socks_changed;
    int local_changed;
    int new_socks_enabled;

    if (m == NULL || remote_bind == NULL)
        return -1;
    if (socks_bind == NULL)
        socks_bind = "127.0.0.1";
    if (strlen(remote_bind) >= 64 || strlen(socks_bind) >= 64 ||
        validate_rows(rules, count) != 0)
        return -1;

    build_table(rules, count, remote_bind, forwards, &forward_count,
                forward_index, &new_socks);
    new_socks_enabled = new_socks != PF_NO_SLOT && rules[new_socks].enabled;
    for (unsigned i = 0; i < count; i++) {
        if (rules[i].rule.kind == PF_RULE_LOCAL && rules[i].enabled)
            new_local_slots[new_local_count++] = i;
    }

    EnterCriticalSection(&m->rules_lock);
    old_count = m->count;
    old_forward_count = m->forward_count;
    old_socks = (unsigned)m->socks_slot;

    local_changed = new_local_count != m->local_listener_count;
    if (!local_changed) {
        for (unsigned k = 0; k < new_local_count; k++) {
            if ((unsigned)m->local_listeners[k].slot != new_local_slots[k] ||
                m->local_listeners[k].port !=
                    rules[new_local_slots[k]].rule.local_port) {
                local_changed = 1;
                break;
            }
        }
    }

    forward_changed = strcmp(remote_bind, m->remote_bind) != 0 ||
                      forward_count != old_forward_count;
    if (!forward_changed) {
        for (unsigned k = 0; k < forward_count; k++) {
            if (m->forward_index[k] != forward_index[k] ||
                m->slots[forward_index[k]].rule.remote_port !=
                    rules[forward_index[k]].rule.remote_port) {
                forward_changed = 1;
                break;
            }
        }
    }

    socks_changed = new_socks != old_socks ||
                    strcmp(socks_bind, m->socks_bind) != 0;
    if (!socks_changed && new_socks != PF_NO_SLOT) {
        socks_changed =
            (rules[new_socks].enabled != 0) !=
                (m->slots[old_socks].enabled != 0) ||
            (new_socks_enabled &&
             rules[new_socks].rule.local_port !=
                 m->slots[old_socks].rule.local_port);
    }

    for (unsigned i = 0; i < count; i++) {
        int keep_bound = 0;

        if (i >= old_count || !row_equals(rules, i, &m->slots[i])) {
            if (i < old_count &&
                rules[i].rule.kind == m->slots[i].rule.kind &&
                (rules[i].enabled != 0) == (m->slots[i].enabled != 0)) {
                /* Only the target changed: the listener stays up.
                   A remote->local row listens on the remote port; a
                   local->remote row listens on the loopback local port. */
                if (rules[i].rule.kind == PF_RULE_LOCAL)
                    keep_bound = rules[i].rule.local_port ==
                                 m->slots[i].rule.local_port;
                else
                    keep_bound = rules[i].rule.remote_port ==
                                 m->slots[i].rule.remote_port;
            }
            slot_reset(&m->slots[i], keep_bound);
        }
        m->slots[i].rule = rules[i].rule;
        m->slots[i].enabled = rules[i].enabled ? 1 : 0;
    }
    for (unsigned i = count; i < old_count; i++) {
        slot_reset(&m->slots[i], 0);
        m->slots[i].enabled = 0;
    }

    m->count = count;
    m->forward_count = forward_count;
    for (unsigned k = 0; k < forward_count; k++)
        m->forward_index[k] = forward_index[k];
    m->socks_slot = (LONG)new_socks;
    snprintf(m->remote_bind, sizeof(m->remote_bind), "%s", remote_bind);
    snprintf(m->socks_bind, sizeof(m->socks_bind), "%s", socks_bind);
    if (forward_changed) {
        for (unsigned k = 0; k < forward_count; k++)
            InterlockedExchange(&m->slots[forward_index[k]].bound, 0);
    }
    LeaveCriticalSection(&m->rules_lock);

    if (forward_changed) {
        if (pf_ssh_set_forwards(m->ssh, forwards, forward_count) != 0) {
            pf_log_write(PF_LOG_ERROR,
                         "forward: apply failed (session not available)");
            return -1;
        }
        pf_log_write(PF_LOG_INFO, "forward: applied %u remote rule(s)",
                     forward_count);
    }

    if (socks_changed) {
        socks_listener_stop(m);
        if (new_socks_enabled) {
            unsigned short port = rules[new_socks].rule.local_port;

            m->socks_listener = socks_listen(m->socks_bind, port);
            if (m->socks_listener == INVALID_SOCKET) {
                pf_log_write(PF_LOG_ERROR, "socks: bind %s:%u failed (error %d)",
                             m->socks_bind, (unsigned)port, WSAGetLastError());
                return -1;
            }
            InterlockedExchange(&m->socks_port, (LONG)port);
            if (m->socks_slot >= 0)
                InterlockedExchange(
                    &m->slots[(unsigned)m->socks_slot].bound, (LONG)port);
            if (strcmp(m->socks_bind, "127.0.0.1") != 0)
                pf_log_write(PF_LOG_WARN,
                             "socks: listening on non-loopback address %s",
                             m->socks_bind);
            m->socks_thread = (HANDLE)_beginthreadex(NULL, 0, socks_thread, m,
                                                     0, NULL);
            if (m->socks_thread == NULL) {
                socks_listener_close(m);
                InterlockedExchange(&m->socks_port, 0);
                if (m->socks_slot >= 0)
                    InterlockedExchange(
                        &m->slots[(unsigned)m->socks_slot].bound, 0);
                pf_log_write(PF_LOG_ERROR,
                             "socks: cannot start listener thread");
                return -1;
            }
            pf_log_write(PF_LOG_INFO, "socks: listening on %s:%u",
                         m->socks_bind, (unsigned)port);
        }
    }

    if (local_changed) {
        local_listener_stop(m);
        if (local_listener_start(m, rules, count) != 0)
            return -1;
    }
    return 0;
}

int pf_forward_exec(pf_forward_manager *m, const char *command,
                    pf_ssh_exec_cb cb, void *opaque)
{
    if (m == NULL || command == NULL)
        return -1;
    return pf_ssh_exec(m->ssh, command, cb, opaque);
}

pf_ssh *pf_forward_ssh(pf_forward_manager *m)
{
    return m != NULL ? m->ssh : NULL;
}

pf_ssh_state pf_forward_state(pf_forward_manager *m, char *detail, size_t capacity)
{
    return pf_ssh_get_state(m != NULL ? m->ssh : NULL, detail, capacity);
}

void pf_forward_get_info(pf_forward_manager *m, pf_ssh_info *out)
{
    pf_ssh_get_info(m != NULL ? m->ssh : NULL, out);
}

unsigned pf_forward_bound_port(pf_forward_manager *m, unsigned rule)
{
    if (m == NULL || rule >= m->count)
        return 0;
    return (unsigned)InterlockedCompareExchange(&m->slots[rule].bound, 0, 0);
}

unsigned pf_forward_socks_port(pf_forward_manager *m)
{
    if (m == NULL)
        return 0;
    return (unsigned)InterlockedCompareExchange(&m->socks_port, 0, 0);
}

unsigned pf_forward_active(pf_forward_manager *m)
{
    return m != NULL ? (unsigned)InterlockedCompareExchange(&m->active, 0, 0) : 0;
}

int pf_forward_socks_stats(pf_forward_manager *m, unsigned *active,
                           unsigned long long *to_target,
                           unsigned long long *to_client)
{
    if (m == NULL)
        return -1;
    if (active != NULL)
        *active = (unsigned)InterlockedCompareExchange(&m->ext_active, 0, 0);
    if (to_target != NULL)
        *to_target = (unsigned long long)InterlockedCompareExchange64(
            &m->ext_to_remote, 0, 0);
    if (to_client != NULL)
        *to_client = (unsigned long long)InterlockedCompareExchange64(
            &m->ext_to_local, 0, 0);
    return 0;
}
