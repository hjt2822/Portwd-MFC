#ifndef PF_SSH_CLIENT_H
#define PF_SSH_CLIENT_H

#include <stddef.h>
#include <wchar.h>

#include <libssh/libssh.h>

/*
 * SSH session core.
 *
 * One pf_ssh owns exactly one libssh session. libssh has no transport vtable,
 * so its TCP socket belongs to libssh, not to IOCP: the SSH transport cannot
 * be shared with the data plane, but every forwarded *channel* can.
 *
 *   session thread - the only thread that touches the ssh_session or any of
 *                    its channels, including exec, forwarding and keepalive.
 *   other threads  - enqueue requests; never call libssh on this session.
 *
 * Host keys: TOFU. An unknown host key is accepted and written to
 * known_hosts; a changed key refuses the connection. There is deliberately
 * no "ignore" option.
 *
 * Reconnect policy: transport failures retry with exponential backoff.
 * Authentication failures and host key mismatches are fatal.
 */

typedef enum {
    PF_SSH_IDLE = 0,
    PF_SSH_CONNECTING,
    PF_SSH_AUTHENTICATING,
    PF_SSH_READY,
    PF_SSH_RETRYING,
    PF_SSH_FATAL,
    PF_SSH_STOPPED
} pf_ssh_state;

typedef struct pf_ssh pf_ssh;

/*
 * Snapshot for the UI. Fields other than state/detail describe the last
 * successfully authenticated session and stay valid across reconnects; kex,
 * cipher and connected_ms are only meaningful while READY. libssh 0.11 has no
 * MAC query, so mac is always empty.
 */
typedef struct {
    pf_ssh_state state;
    char detail[512];
    char hostkey_fp[128]; /* "SHA256 aa:bb:..." of the server key */
    char auth[40];        /* "password" or "publickey:ssh-ed25519" */
    char kex[64];
    char cipher[64];
    char mac[64];
    unsigned long long connected_ms; /* age of the current READY session, 0 otherwise */
} pf_ssh_info;

/* libssh never writes a single CHANNEL_DATA frame with more payload than
   this (RFC 4253 initially, ssh_options_get CHANNEL_DATA after a config
   message). Buffers at least this large keep one frame per libssh call. */
#define PF_SSH_CHANNEL_MAX_PACKET 32768u
#define PF_SSH_CHANNEL_DATA_MAX 65536u

/* ------------------------------------------------------------------ */
/* Configuration                                                      */
/* ------------------------------------------------------------------ */

/*
 * One remote forward. port == 0 asks the server for an ephemeral port; the
 * real port is reported through PF_SSH_EV_FORWARD_BOUND.
 */
typedef struct {
    char address[64];    /* "localhost", "0.0.0.0", "" (server default) */
    unsigned short port;
} pf_ssh_forward;

typedef struct {
    char host[256];      /* UTF-8 */
    unsigned short port; /* 0 -> 22 */
    char user[128];      /* UTF-8 */
    const char *password; /* NULL or empty -> public key auth */
    wchar_t key_path[1024];
    wchar_t known_hosts[1024]; /* empty -> %USERPROFILE%\.ssh\known_hosts */
    unsigned keepalive_ms;     /* 0 -> 15000 */
    unsigned connect_timeout_s; /* 0 -> 10 */
} pf_ssh_options;

/* ------------------------------------------------------------------ */
/* Events                                                             */
/* ------------------------------------------------------------------ */

typedef enum {
    PF_SSH_EV_FORWARD_BOUND = 0, /* rule bound; port = actual port */
    PF_SSH_EV_CONNECT_FAIL,      /* transient; retrying */
    PF_SSH_EV_FORWARD_FAIL,      /* fatal; session is being torn down */
    PF_SSH_EV_CHANNEL,           /* forwarded connection; see below */
    PF_SSH_EV_DIRECT             /* result of pf_ssh_direct_open(); see below */
} pf_ssh_event_type;

typedef struct {
    pf_ssh_event_type type;
    unsigned rule;
    unsigned port;
    /*
     * PF_SSH_EV_CHANNEL: accepted nonblocking channel. All access, including
     * pf_ssh_channel_free(), must occur on the session callback thread. Never
     * hand the raw channel to a socket worker. Release before disconnect;
     * channel pointers cannot survive their session.
     *
     * PF_SSH_EV_DIRECT: channel is the opened direct-tcpip channel, or NULL
     * when the open failed or was cancelled; token is the caller's pointer.
     */
    ssh_channel channel;
    const char *detail;
    void *token;
} pf_ssh_event;

typedef struct {
    /* Both run on the session thread. */
    void (*on_state)(pf_ssh_state state, const char *detail, void *ctx);
    void (*on_event)(const pf_ssh_event *ev, void *ctx);
    /* Session-thread-only, bounded/nonblocking work. Returns the number of
       live channels so the session loop can pick an idle vs active wait. */
    int (*on_tick)(void *ctx);
    /* Exactly once per authenticated session, before any session destruction. */
    void (*on_session_closing)(void *ctx);
    /* Optional exclusive service, on the session thread after authentication.
       Owns all session I/O until return; no forwarding/shell loop or reconnect.
       stop_event is a borrowed Win32 event; never close it. */
    void (*run_service)(ssh_session session, void *stop_event, void *ctx);
} pf_ssh_callbacks;

/* ------------------------------------------------------------------ */
/* Lifecycle                                                          */
/* ------------------------------------------------------------------ */

/* Returns 0 on success and sets *out. */
int pf_ssh_start(pf_ssh **out, const pf_ssh_options *opt,
                 const pf_ssh_callbacks *cb, void *ctx);

/*
 * Queues the forward table for the current session and every reconnect.
 * Returns 0 when accepted, including before READY; binding is asynchronous.
 */
int pf_ssh_set_forwards(pf_ssh *s, const pf_ssh_forward *fw, unsigned count);

/* Signals stop and joins the session thread, completing accepted exec requests
   before returning. Do not call from a callback. Safe on NULL. */
void pf_ssh_stop(pf_ssh *s);

/* 功能：线程安全地获取当前 SSH 状态，并可选写出状态详情。 */
pf_ssh_state pf_ssh_get_state(pf_ssh *s, char *detail, size_t detail_cb);

/* Read-only snapshot, safe from any thread. out is zeroed when s is NULL. */
void pf_ssh_get_info(pf_ssh *s, pf_ssh_info *out);

/* Fills the default OpenSSH known_hosts path. 0 on success. */
int pf_ssh_default_known_hosts(wchar_t *dst, size_t dst_cch);

/* Returns a duplicated auto-reset wake event. Caller closes its handle.
   Publishers may retain this handle after pf_ssh_stop without retaining s. */
void *pf_ssh_duplicate_wake(pf_ssh *s);

/* ------------------------------------------------------------------ */
/* Channels                                                           */
/* ------------------------------------------------------------------ */

/* Session-thread-only check that the channel's parent is nonblocking.
   Does not change session blocking mode. 0 on success. */
int pf_ssh_channel_prepare(ssh_channel ch);

/* Closes and frees a channel handed over by an event. */
void pf_ssh_channel_free(ssh_channel ch);

/* ------------------------------------------------------------------ */
/* Exec (one-shot remote command)                                     */
/* ------------------------------------------------------------------ */

typedef void (*pf_ssh_exec_cb)(int exit_status, const char *output,
                               void *opaque);

/*
 * Queues `command` while READY (at most 16 outstanding requests), capturing
 * stdout up to 4 KiB and draining stderr. Returns -1 if rejected, without a
 * callback. Accepted requests invoke cb exactly once on the session thread,
 * including cancellation on disconnect/stop. Negative status means failure.
 * Output is valid only during cb. Do not call pf_ssh_stop() from cb.
 */
int pf_ssh_exec(pf_ssh *s, const char *command, pf_ssh_exec_cb cb,
                void *opaque);

/* Persistent lightweight interactive shell. Input is UTF-8; output callback
   runs on the session thread and output is valid only during the callback. */
typedef void (*pf_ssh_shell_output_cb)(const char *output, size_t length,
                                      void *opaque);
typedef void (*pf_ssh_shell_state_cb)(const char *detail, void *opaque);
/* 功能：请求会话线程启动持久 shell，并注册输出和状态回调。 */
int pf_ssh_shell_start(pf_ssh *s, pf_ssh_shell_output_cb cb, void *opaque,
                       pf_ssh_shell_state_cb state_cb);
/* 功能：查询持久 shell 是否已启动。 */
int pf_ssh_shell_is_started(pf_ssh *s);
/* 功能：将输入数据排队写入远端持久 shell。 */
int pf_ssh_shell_write(pf_ssh *s, const char *input, size_t length);
/* 功能：请求调整远端持久 shell 的终端列数和行数。 */
int pf_ssh_shell_resize(pf_ssh *s, unsigned cols, unsigned rows);
/* 功能：请求向远端持久 shell 发送 Ctrl-C 中断字符。 */
int pf_ssh_shell_interrupt(pf_ssh *s);

/* ------------------------------------------------------------------ */
/* Direct forwarding (SOCKS5 data path)                               */
/* ------------------------------------------------------------------ */

/*
 * Asks the session thread to open a direct-tcpip channel to host:port.
 * Queues only while READY (at most 32 outstanding) and returns -1 if
 * rejected. On completion PF_SSH_EV_DIRECT is delivered on the session
 * thread exactly once, carrying `token`; channel is NULL on failure or
 * cancellation. The callback owns a non-NULL channel. Cancellation on
 * disconnect means a token can never outlive its session unnoticed.
 */
int pf_ssh_direct_open(pf_ssh *s, const char *host, unsigned short port,
                       void *token);

/*
 * Cancels queued and active direct opens, delivering PF_SSH_EV_DIRECT with a
 * NULL channel for each, and returns once no request remains outstanding.
 * Used before rebuilding a SOCKS listener while the session stays up; new
 * direct opens are rejected until the cancellation completes. 0 on success,
 * -1 on timeout (requests may still be delivered later).
 */
int pf_ssh_cancel_direct(pf_ssh *s, unsigned timeout_ms);

#endif /* PF_SSH_CLIENT_H */