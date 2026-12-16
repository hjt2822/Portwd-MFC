#ifndef PF_CONFIG_H
#define PF_CONFIG_H

#include <stddef.h>
#include <wchar.h>
#include <windows.h>

/*
 * cfg.ini compatibility and migration.
 *
 * The Delphi build stores its settings in cfg.ini next to the executable,
 * section [frmMain], with the password RC4-obfuscated. Version 2 keeps the
 * same file name and section so existing installs upgrade in place, but:
 *
 *   - ConfigVersion=2 is written;
 *   - the password moves to DPAPI (SSHPassEnc), the RC4 key is dropped;
 *   - RemotePortN="" still means "SOCKS5 on LocalPortN", exactly as before;
 *   - ForwardModeN=local plus TargetHostN marks a local->remote rule, while
 *     files without ForwardModeN keep their original remote->local meaning.
 *
 * Rules are loaded until the first missing RemotePortN/LocalPortN pair.
 */

#define PF_CONFIG_SECTION     "frmMain"
#define PF_CONFIG_VERSION     2
#define PF_CONFIG_MAX_RULES   64
#define PF_CONFIG_MAX_HOSTS   8

typedef enum {
    PF_RULE_FORWARD = 0, /* server remote_port -> 127.0.0.1:local_port */
    PF_RULE_SOCKS   = 1, /* SOCKS5 listener on local_port */
    PF_RULE_LOCAL   = 2  /* 127.0.0.1:local_port -> target_host:remote_port */
} pf_rule_kind;

typedef enum {
    PF_AUTH_KEY      = 0,
    PF_AUTH_PASSWORD = 1
} pf_auth_mode;

typedef struct {
    pf_rule_kind kind;
    unsigned short remote_port; /* forward: server listen; local: target port */
    unsigned short local_port;  /* forward: target; local/socks: listen port */
    char target_host[256];      /* PF_RULE_LOCAL only, UTF-8 */
} pf_rule;

/* One remembered server endpoint and the credentials saved with it. */
typedef struct {
    char host[256];      /* UTF-8 */
    unsigned short port;
    pf_auth_mode auth_mode;
    wchar_t key_path[1024];
    char *password;      /* UTF-8 heap string, NULL when empty; wiped on free */
} pf_host_record;

typedef struct {
    char host[256];      /* UTF-8 */
    unsigned short port; /* 0 -> libssh default 22 */
    char user[128];      /* UTF-8, defaults to "root" like the original */
    char *password;      /* UTF-8 heap string, NULL when empty; wiped on free */
    wchar_t key_path[1024];
    char socks_bind[64]; /* UTF-8, defaults to "127.0.0.1" */
    int start_minimized;
    int autostart;
    int auto_reconnect;  /* persisted UI setting; defaults to 1 */
    int theme;           /* persisted UI theme: 0 forest, 1 ocean, 2 light */
    wchar_t terminal_font[LF_FACESIZE]; /* persisted terminal font family */
    int terminal_font_px; /* logical font size at 96 DPI */
    int terminal_highlight; /* 0 off, 1 local rules */
    int terminal_scheme; /* 0 graphite, 1 ocean */
    pf_auth_mode auth_mode; /* persisted credential mode; defaults to key */

    /* Standalone SOCKS5 server (socks_server.c), independent of the rules. */
    int socks_server_enabled;         /* defaults to 0 */
    char socks_server_bind[64];       /* UTF-8, defaults to "127.0.0.1" */
    unsigned short socks_server_port; /* defaults to 1080 */
    int socks_server_exit;            /* 0 SSH tunnel, 1 direct from here */
    int socks_server_auth;            /* 0 none, 1 username/password */
    char socks_server_user[64];       /* UTF-8 */
    char *socks_server_password;      /* UTF-8 heap, NULL when empty */
    char socks_server_allow[512];     /* UTF-8 IP/CIDR list, empty = all */

    int rule_count;
    pf_rule rules[PF_CONFIG_MAX_RULES];

    /* load diagnostics for the UI and for the one-time migration */
    int loaded_from_legacy;     /* file had no ConfigVersion=2 */
    int password_needs_save;    /* password came from RC4 and must be re-saved */
    int password_lost;          /* Enc present but DPAPI refused it */

    /* Recently used server addresses with their credentials, newest first. */
    pf_host_record host_history[PF_CONFIG_MAX_HOSTS];
    int host_history_count;
} pf_config;

/* Fills cfg with defaults (user "root", port 22, bind 127.0.0.1). */
void pf_config_init(pf_config *cfg);

/*
 * Loads from ini_path. A missing file is not an error: defaults are kept and
 * 0 is returned. Returns -1 only if the file exists but cannot be read.
 *
 * cfg must be zero-initialized or have been filled by pf_config_init /
 * pf_config_load; the previous contents are released first.
 */
int pf_config_load(pf_config *cfg, const wchar_t *ini_path);

/* Writes atomically (temp file + MoveFileEx). Returns 0 on success. */
int pf_config_save(const pf_config *cfg, const wchar_t *ini_path);

/* exe_dir\cfg.ini */
int pf_config_default_path(wchar_t *dst, size_t dst_cch);

/*
 * Adds a rule. Returns 0 on success, -1 if the table is full or the rule is
 * invalid (forward/local rules need both ports; SOCKS needs local_port).
 * target_host is used only by PF_RULE_LOCAL and defaults to "127.0.0.1".
 */
int pf_config_add_rule(pf_config *cfg, pf_rule_kind kind,
                       unsigned short remote_port, unsigned short local_port);
int pf_config_add_rule_ex(pf_config *cfg, pf_rule_kind kind,
                          unsigned short remote_port, unsigned short local_port,
                          const char *target_host);

int pf_config_remove_rule(pf_config *cfg, int index);

/*
 * Replaces the rule at index without moving it. Same field validation as
 * pf_config_add_rule_ex; the runtime enable switch is owned by the caller.
 * Returns 0 on success, -1 on an invalid index or rule.
 */
int pf_config_set_rule(pf_config *cfg, int index, pf_rule_kind kind,
                       unsigned short remote_port, unsigned short local_port,
                       const char *target_host);

/*
 * Records host and its endpoint/credentials as the newest history entry.
 * Matching is case-insensitive on host; an existing entry is replaced and
 * moved to the front, and the table is capped at PF_CONFIG_MAX_HOSTS.
 * password may be NULL or empty; port 0 defaults to 22.
 */
void pf_config_record_host(pf_config *cfg, const char *host,
                           unsigned short port, pf_auth_mode auth_mode,
                           const wchar_t *key_path, const char *password);

/* Wipes and releases heap members. Safe to call twice. */
void pf_config_free(pf_config *cfg);

#endif /* PF_CONFIG_H */