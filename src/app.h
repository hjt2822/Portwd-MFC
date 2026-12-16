#ifndef PF_APP_H
#define PF_APP_H

#include "socks_server.h"
#include "config.h"

#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Application shell (P0) and control thread (P3).
 *
 * Owns the process-wide log sink and posts every line to the main window so
 * the UI can display it. The message handler owns the heap string:
 *
 *   PF_WM_APP_LOG     wParam = pf_log_level, lParam = wchar_t * (freed by UI)
 *   PF_WM_APP_TERM    wParam = pf_term_kind; raw bytes use pf_term_packet *
 *   PF_WM_APP_RESTORE posted by a second instance to raise the first window
 *
 * Threading: the GUI thread only calls pf_app_*; this module owns the
 * pf_config and the pf_forward_manager on its control thread. Snapshots are
 * copied under a lock so the UI never touches a manager pointer.
 */

#define PF_WM_APP_LOG     (WM_APP + 1)
#define PF_WM_APP_RESTORE (WM_APP + 2)
#define PF_WM_APP_TERM    (WM_APP + 3)

#define PF_WM_APP_TERM_RAW (WM_APP + 4)

typedef struct {
    size_t length;
    unsigned generation;
    char bytes[];
} pf_term_packet;

/* Kind carried in legacy PF_WM_APP_TERM status/exec messages. */
typedef enum {
    PF_TERM_OUT = 0, /* remote stdout */
    PF_TERM_CMD,     /* the submitted command, echoed */
    PF_TERM_STATUS,  /* local notices such as the exit code */
    PF_TERM_APPEND   /* continuation of the current remote output line */
} pf_term_kind;

typedef enum {
    PF_APP_OFFLINE = 0,
    PF_APP_CONNECTING,
    PF_APP_ONLINE,
    PF_APP_RETRYING,
    PF_APP_FATAL,
    PF_APP_STOPPING
} pf_app_state;

/* One row of the rule table. Rule order matches the full runtime index that
   pf_forward_get_rule() expects. */
typedef struct {
    pf_rule rule;
    int enabled; /* runtime switch; not persisted */
    unsigned bound_port;
    unsigned active;
    unsigned total;
    unsigned long long to_remote;
    unsigned long long to_local;
} pf_app_rule;

/* One remembered server endpoint exposed to the GUI without its password. */
typedef struct {
    char host[256];
    unsigned short port;
    pf_auth_mode auth_mode;
    wchar_t key_path[1024];
    int has_password;
} pf_app_host;

/* Read-only copy for the GUI; no password and no manager pointer. */
typedef struct {
    pf_app_state terminal_state;
    int terminal_ready;
    unsigned terminal_generation;
    char terminal_detail[512];
    pf_app_state state;
    int ssh_state; /* pf_ssh_state */
    char detail[512];
    char hostkey_fp[128];
    char auth[40];
    char kex[64];
    char cipher[64];
    char mac[64];
    unsigned long long connected_ms;

    int rule_total;
    int rule_enabled;
    int rule_bound;
    unsigned active;
    unsigned long long to_remote;
    unsigned long long to_local;
    pf_app_rule rules[PF_CONFIG_MAX_RULES];
    unsigned rules_seq;   /* bumped after every rule command */
    int socks_bind_nonloopback;

    /* Standalone SOCKS5 server state (empty unless enabled). */
    int socks_server_enabled;
    int socks_server_listening;
    int socks_server_exit;
    int socks_server_auth;
    char socks_server_bind[64];
    unsigned short socks_server_port;
    char socks_server_user[64];
    char socks_server_allow[512];
    int socks_server_has_password;
    unsigned socks_server_active;
    unsigned socks_server_total;
    unsigned socks_server_rejected;
    unsigned long long socks_server_to_target;
    unsigned long long socks_server_to_client;
    char socks_server_detail[256];

    char host[256];
    unsigned short port;
    char user[128];
    wchar_t key_path[1024];
    pf_auth_mode auth_mode;
    int start_minimized;
    int autostart;
    int auto_reconnect;
    int theme;
    wchar_t terminal_font[LF_FACESIZE];
    int terminal_font_px;
    int terminal_highlight;
    int terminal_scheme;
    int legacy_migrated; /* the legacy cfg.ini was converted this session */
    int password_lost;   /* SSHPassEnc exists but DPAPI refused it */
    pf_app_host host_history[PF_CONFIG_MAX_HOSTS]; /* newest first */
    int host_history_count;
} pf_app_snapshot;

/* Editable connection settings; password is UTF-8 and optional. */
typedef struct {
    char host[256];
    unsigned short port;
    char user[128];
    const char *password;
    wchar_t key_path[1024];
    pf_auth_mode auth_mode;
    int start_minimized;
    int autostart;
    int auto_reconnect;
    int theme;
    wchar_t terminal_font[LF_FACESIZE];
    int terminal_font_px;
    int terminal_highlight;
    int terminal_scheme;
} pf_app_credentials;

/* Opens the log file, loads cfg.ini, starts the control thread. */
int pf_app_init(HWND window);

/* Saves cfg.ini, stops the session and joins the control thread. Call before
   destroying `window`. */
void pf_app_shutdown(void);

/* Copies the latest snapshot. Safe from the GUI thread. */
void pf_app_get_snapshot(pf_app_snapshot *out);

/* Copies the stored password into dst (UTF-8 -> UTF-16). Returns 0 when a
   password exists, 1 when empty, -1 on conversion failure. */
int pf_app_get_password(wchar_t *dst, size_t dst_cch);

/* Same as above for the standalone SOCKS5 server credential. */
int pf_app_get_socks_password(wchar_t *dst, size_t dst_cch);

/* Copies the stored password of host history entry index (UTF-8 -> UTF-16).
   Returns 0 when a password exists, 1 when empty or index is invalid,
   -1 on conversion failure. */
int pf_app_get_host_password(int index, wchar_t *dst, size_t dst_cch);

/* Persists the standalone SOCKS5 server settings and starts/stops the
   listener accordingly. Returns 0 when queued, -1 on invalid input or a full
   queue. The password is encrypted with DPAPI before it reaches cfg.ini. */
int pf_app_socks_server_apply(const pf_socks_options *options);

/* Queues a connection. Returns 0 when queued, -1 when a session already
   exists or the queue is full. */
int pf_app_connect(const pf_app_credentials *creds);

/* Queues teardown of the current session (safe when offline). */
void pf_app_disconnect(void);

/* Persists editable settings without touching the running session. */
int pf_app_save_config(const pf_app_credentials *creds);

/*
 * Rule editing. Offline changes only update cfg.ini; while a session exists
 * they are applied through pf_forward_apply_rules() and rolled back when the
 * runtime rejects them. All return 0 when the command was queued.
 */
int pf_app_add_rule(pf_rule_kind kind, unsigned short remote_port,
                    unsigned short local_port);
/* 功能：提交新增转发或 SOCKS5 规则的请求，并支持指定本地转发的目标主机。 */
int pf_app_add_rule_ex(pf_rule_kind kind, unsigned short remote_port,
                       unsigned short local_port, const char *target_host);
/* Updates in place, preserving direction and enabled state. */
int pf_app_update_rule(int index, const pf_rule *rule);
/* 功能：异步提交删除指定索引规则的请求。 */
int pf_app_remove_rule(int index);
/* Re-inserts a deleted row (undo), restoring its runtime switch. */
int pf_app_restore_rule(int index, const pf_rule *rule, int enabled);
/* Runtime-only switches; rejected while no session exists. */
int pf_app_set_rule_enabled(int index, int enabled);
/* 功能：提交批量启用或停用全部规则的请求，仅影响运行时状态且无会话时拒绝执行。 */
int pf_app_set_all_rules(int enabled);

/* Runs one command on the live session; the command and its stdout are posted
   to the UI terminal over PF_WM_APP_TERM. Returns 0 when queued, -1 when the
   command is empty or the queue is full. */
int pf_app_exec(const char *command);
/* 功能：复制凭据并异步提交独立 SFTP 会话连接请求。 */
int pf_app_sftp_connect(const pf_app_credentials *creds);
/* 功能：取消当前 SFTP 操作，并异步提交断开 SFTP 会话的请求。 */
int pf_app_sftp_disconnect(void);
/* 功能：复制凭据并异步提交独立终端 SSH 会话连接请求。 */
int pf_app_terminal_connect(const pf_app_credentials *creds);
/* 功能：异步提交断开独立终端 SSH 会话的请求。 */
int pf_app_terminal_disconnect(void);
/* 功能：提交兼容性的 shell 启动请求；独立终端认证成功后会自动启动 shell。 */
int pf_app_shell_start(void);
#ifdef PF_APP_TEST
/* 功能：使用指定主机密钥文件启动测试控制线程，不读取应用目录中的配置、凭据或日志。 */
int pf_app_init_test(HWND window, const wchar_t *known_hosts);
#endif
/* Bounded atomic queue submission; below the SSH layer's 4096-byte buffer. */
#define PF_APP_SHELL_INPUT_MAX 2048u
/* 功能：复制长度不超过 PF_APP_SHELL_INPUT_MAX 的终端输入，附带会话代次异步提交。 */
int pf_app_shell_write(const char *input, size_t length);
/* 功能：校验终端行列数并异步提交 shell 窗口尺寸调整请求。 */
int pf_app_shell_resize(unsigned cols, unsigned rows);
/* 功能：为当前终端会话异步提交 shell 中断请求。 */
int pf_app_shell_interrupt(void);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* PF_APP_H */
