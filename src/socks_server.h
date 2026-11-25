#ifndef PF_SOCKS_SERVER_H
#define PF_SOCKS_SERVER_H

/* Only a pointer is needed here. Keeping forward.h (and its winsock2.h chain)
   out of this header lets it be included after windows.h. */
struct pf_forward_manager;
typedef struct pf_forward_manager pf_forward_manager;

/*
 * Standalone SOCKS5 server, independent of the rule table.
 *
 * Unlike the PF_RULE_SOCKS row (loopback-only, SSH-only, no authentication),
 * this listener is meant for other machines: it can bind any address, accept
 * RFC 1929 username/password authentication, restrict clients by IP/CIDR and
 * either reuse the SSH session's direct-tcpip channels or connect directly
 * from this machine.
 *
 * Exactly one instance exists per process. All entry points may be called
 * from the control thread; get_status is safe from any thread.
 */

#define PF_SOCKS_SERVER_MAX_CLIENTS 64
#define PF_SOCKS_SERVER_HANDSHAKE_MS 10000
#define PF_SOCKS_SERVER_CONNECT_MS 10000

typedef struct {
    int enabled;
    int exit_mode;    /* 0 = SSH tunnel, 1 = direct from this machine */
    int prefer_ipv6;  /* resolve/connect targets over IPv6 first */
    int auth_mode;    /* 0 = no authentication, 1 = RFC 1929 */
    char bind[64];    /* UTF-8 numeric address; empty -> 127.0.0.1 */
    unsigned short port;
    char username[64];
    char password[128];
    char allow[512];  /* comma/space separated IP or CIDR; empty = all */
} pf_socks_options;

typedef struct {
    int enabled;
    int listening;
    int exit_mode;
    int auth_mode;
    unsigned active;   /* live relays (SSH mode is merged from the session) */
    unsigned total;    /* TCP clients accepted since start */
    unsigned rejected; /* refused by ACL, capacity or authentication */
    unsigned long long to_target;
    unsigned long long to_client;
    char bind[64];
    unsigned short port;
    char detail[256];
} pf_socks_status;

/* Stops any running listener, then starts a new one. Returns 0 when the
   listener is running (or options->enabled is zero), -1 on failure; the
   reason is available through pf_socks_server_get_status(). */
int pf_socks_server_start(const pf_socks_options *options,
                          pf_forward_manager *forward);

/* Stops the listener and closes every direct connection it owns. Connections
   already handed to the SSH session are reclaimed by pf_forward_stop(). */
void pf_socks_server_stop(void);

/* Updates the session used by the SSH exit path. NULL while offline. */
void pf_socks_server_set_forward(pf_forward_manager *forward);

/* Snapshot for the UI; out is zeroed when it is NULL. Any thread. */
void pf_socks_server_get_status(pf_socks_status *out);

#endif /* PF_SOCKS_SERVER_H */
