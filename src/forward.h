#ifndef PF_FORWARD_H
#define PF_FORWARD_H

#include "config.h"
#include "ssh_client.h"

typedef struct pf_forward_manager pf_forward_manager;

/* Runtime rule set. The array order is the full UI row order: SOCKS occupies
   an index like any forward rule. Disabled rows stay in the list but are not
   bound. At most one SOCKS rule is accepted; it opens a loopback SOCKS5
   CONNECT listener on its local_port. PF_RULE_LOCAL rows open a loopback
   listener on local_port and relay each client to target_host:remote_port
   through an SSH direct-tcpip channel (the host is resolved server-side).
   Remote bind address is explicit ("0.0.0.0" matches legacy behavior);
   socks_bind NULL means "127.0.0.1". Accepted connections keep the target
   they were opened with. */
int pf_forward_start(pf_forward_manager **out, const pf_ssh_options *options,
                     const pf_rule *rules, unsigned count,
                     const char *remote_bind, const char *socks_bind);
/* Stops SSH first (delivering outstanding direct-open results), then joins the
   SOCKS thread, then cancels/drains IOCP. Never call from a callback. */
void pf_forward_stop(pf_forward_manager *manager);
pf_ssh_state pf_forward_state(pf_forward_manager *manager,
                               char *detail, size_t capacity);
/* Session snapshot for the UI; forwards to pf_ssh_get_info(). Any thread. */
void pf_forward_get_info(pf_forward_manager *manager, pf_ssh_info *out);

/* One row of the runtime rule set. */
typedef struct {
    pf_rule rule;
    int enabled;
} pf_forward_rule;

/* Per-row snapshot for the UI; counters are cumulative since the last time
   the row definition changed. */
typedef struct {
    unsigned bound_port; /* 0 while unbound */
    int enabled;
    unsigned long long to_remote; /* bytes client -> SSH channel */
    unsigned long long to_local;  /* bytes SSH channel -> local target */
    unsigned active;
    unsigned total;
    unsigned long long last_activity_ms; /* GetTickCount64, 0 = never */
} pf_forward_rule_status;

/*
 * Applies a complete rule set without reconnecting. Unchanged rows keep their
 * channels and counters; removed, disabled or redefined rows have their relay
 * channels closed and counters reset. Enabled forward rows are rebound through
 * pf_ssh_set_forwards(), so every remote listener has a short unbound window.
 * SOCKS listeners are rebuilt when the SOCKS row changes; local->remote
 * loopback listeners are rebuilt only when a local row's port, position or
 * enabled state changes. In-flight CONNECTs are cancelled first. Validation
 * mirrors pf_forward_start(): at most 64 rows, one SOCKS row, non-zero local
 * ports, unique non-zero remote ports, and for local rows a non-empty target
 * host plus a loopback port no other client-side listener uses. Returns
 * -1 on invalid input or a failed listener; the existing set is left in place
 * whenever validation fails. Control thread only.
 */
int pf_forward_apply_rules(pf_forward_manager *manager,
                           const pf_forward_rule *rules, unsigned count,
                           const char *remote_bind, const char *socks_bind);
/* Same as apply, toggling one existing row. Control thread only. */
int pf_forward_set_enabled(pf_forward_manager *manager, unsigned index,
                           int enabled);
/* Full-index row snapshot. Safe from any thread. 0 on success. */
int pf_forward_get_rule(pf_forward_manager *manager, unsigned index,
                        pf_forward_rule_status *out);

/* Full index (SOCKS included), 0 until bound. */
unsigned pf_forward_bound_port(pf_forward_manager *manager, unsigned rule);
/* SOCKS5 listen port, 0 when no SOCKS listener is running. */
unsigned pf_forward_socks_port(pf_forward_manager *manager);
unsigned pf_forward_active(pf_forward_manager *manager);

/* Hands an accepted SOCKS5 client socket to the session for an SSH
   direct-tcpip exit. On success (0) the manager owns the socket: it sends the
   SOCKS success reply and relays through IOCP. On failure (-1) the caller
   still owns the socket and must reply and close it. Any thread. */
int pf_forward_socks_attach(pf_forward_manager *manager, SOCKET socket,
                            const char *host, unsigned short port);
/* Toggles IPv6-preferred targets for every SOCKS5 SSH exit. When enabled,
   domain targets are resolved AAAA-first on this machine and the numeric IPv6
   address is sent in the direct-tcpip request, so the server cannot fall back
   to IPv4; IPv4 literals and names without AAAA keep the old behavior.
   Applies to rule rows and to clients handed over by socks_server.c.
   Any thread. */
void pf_forward_set_prefer_ipv6(pf_forward_manager *manager, int enable);
/* Traffic of external SOCKS5 clients attached through the call above. Used by
   the control thread to report SSH-exit statistics. 0 on success. */
int pf_forward_socks_stats(pf_forward_manager *manager, unsigned *active,
                           unsigned long long *to_target,
                           unsigned long long *to_client);
/* Replaces the local target of one forward rule (full index). The remote
   listener is untouched; connections already accepted keep the target they
   were opened with. Safe from any thread. 0 on success. */
int pf_forward_set_rule(pf_forward_manager *manager, unsigned rule,
                        unsigned short local_port);

/* Runs a one-shot command on the forwarding session (see pf_ssh_exec).
   Provided for acceptance checks and diagnostics; the session thread stays
   the only thread that touches libssh. */
int pf_forward_exec(pf_forward_manager *manager, const char *command,
                    pf_ssh_exec_cb cb, void *opaque);
pf_ssh *pf_forward_ssh(pf_forward_manager *manager);

#endif
