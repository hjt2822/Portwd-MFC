#include "ssh_client.h"

#include "log.h"
#include "util.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#include <windows.h>
#include <process.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libssh/libssh.h>
#include <libssh/server.h> /* ssh_send_keepalive only lives here */
#define PF_SSH_MAX_FORWARDS 64
#define PF_EXEC_OUTPUT_MAX 4096
#define PF_EXEC_DEADLINE_MS 20000
#define PF_EXEC_MAX 16
#define PF_DIRECT_MAX 32
#define PF_DIRECT_DEADLINE_MS 15000
#define PF_SHELL_IDLE_TIMEOUT_MS 600000

typedef struct exec_req {
    struct exec_req *next;
    char *command;
    pf_ssh_exec_cb cb;
    void *opaque;
    ssh_channel channel;
    unsigned phase;
    DWORD started;
    size_t output_len;
    char output[PF_EXEC_OUTPUT_MAX + 1];
} exec_req;

typedef struct direct_req {
    struct direct_req *next;
    char *host;
    unsigned short port;
    void *token;
    ssh_channel channel;
    DWORD started;
} direct_req;

static void progress_exec(pf_ssh *s, ssh_session session);
static void progress_shell(pf_ssh *s, ssh_session session);
static void cancel_exec(pf_ssh *s);
static void progress_direct(pf_ssh *s, ssh_session session);
static void cancel_direct(pf_ssh *s);
static int handle_messages(pf_ssh *s, ssh_session session);

struct pf_ssh {
    HANDLE thread;
    HANDLE stop_evt;
    HANDLE fwd_evt;      /* forward table changed */
    pf_ssh_options opt;
    char *password_owned;
    pf_ssh_callbacks cb;
    void *ctx;

    CRITICAL_SECTION lock; /* everything below */
    pf_ssh_state state;
    char detail[512];
    char hostkey_fp[128];
    char auth[40];
    char kex[64];
    char cipher[64];
    unsigned long long connected_at; /* set when READY is published */
    pf_ssh_forward forwards[PF_SSH_MAX_FORWARDS];
    unsigned forward_count;
    unsigned bound[PF_SSH_MAX_FORWARDS];
    /* What pf_ssh_set_forwards() queued; copied into forwards[] when the
       next (or current) session binds successfully. */
    pf_ssh_forward pending[PF_SSH_MAX_FORWARDS];
    unsigned pending_count;
    int forward_table_dirty;
    exec_req *exec_head;
    exec_req *exec_tail;
    unsigned exec_count;
    /* Session-thread-only active command. */
    exec_req *active_exec;
    ssh_channel shell_channel;
    pf_ssh_shell_output_cb shell_output;
    pf_ssh_shell_state_cb shell_state;
    void *shell_opaque;
    ULONGLONG shell_last_activity;
    int shell_report_disconnect;
    char shell_input[4096];
    size_t shell_input_len;
    int shell_start_requested;
    int shell_opening;
    int shell_started;
    int shell_phase;
    int shell_interrupt_requested;
    unsigned shell_cols;
    unsigned shell_rows;
    int shell_resize_requested;
    direct_req *direct_head;
    direct_req *direct_tail;
    unsigned direct_count;
    HANDLE direct_idle;
    volatile LONG direct_cancel;
    /* Session-thread-only active channel open. */
    direct_req *active_direct;
};

/* ------------------------------------------------------------------ */
/* libssh global init                                                 */
/* ------------------------------------------------------------------ */

static INIT_ONCE g_init_once = INIT_ONCE_STATIC_INIT;
static int g_init_rc = -1;

/* 功能：通过一次性初始化回调初始化 libssh 全局状态并保存结果。 */
static BOOL CALLBACK init_libssh(PINIT_ONCE once, PVOID param, PVOID *ctx)
{
    (void)once;
    (void)param;
    (void)ctx;
    g_init_rc = ssh_init();
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* state reporting                                                    */
/* ------------------------------------------------------------------ */

/* 功能：在线程安全地更新 SSH 状态和详情后，通知状态回调。 */
static void set_state(pf_ssh *s, pf_ssh_state state, const char *fmt, ...)
{
    char detail[512];
    pf_ssh_callbacks cb;
    void *ctx;

    detail[0] = '\0';
    if (fmt != NULL) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(detail, sizeof(detail), fmt, ap);
        va_end(ap);
    }

    EnterCriticalSection(&s->lock);
    s->state = state;
    memcpy(s->detail, detail, sizeof(s->detail));
    s->connected_at = state == PF_SSH_READY ? GetTickCount64() : 0;
    cb = s->cb;
    ctx = s->ctx;
    LeaveCriticalSection(&s->lock);

    if (cb.on_state != NULL)
        cb.on_state(state, detail, ctx);
}

/* 功能：构造并分发 SSH 事件；没有事件回调时释放传入的通道。 */
static void emit(pf_ssh *s, pf_ssh_event_type type, unsigned rule,
                 unsigned port, ssh_channel ch, const char *detail)
{
    pf_ssh_event ev;
    pf_ssh_callbacks cb;

    EnterCriticalSection(&s->lock);
    cb = s->cb;
    LeaveCriticalSection(&s->lock);
    if (cb.on_event == NULL) {
        if (ch != NULL)
            pf_ssh_channel_free(ch);
        return;
    }

    memset(&ev, 0, sizeof(ev));
    ev.type = type;
    ev.rule = rule;
    ev.port = port;
    ev.channel = ch;
    ev.detail = detail;
    cb.on_event(&ev, s->ctx);
}

/* 功能：检查 SSH 会话线程是否已收到停止信号。 */
static int stop_requested(pf_ssh *s)
{
    return WaitForSingleObject(s->stop_evt, 0) == WAIT_OBJECT_0;
}

/* 功能：存在活动通道时等待停止/转发表事件或 SSH 套接字可读；套接字完成事件触发 fwd_evt，
   但 SSH 入站数据没有对应事件，故直接等待 SSH 套接字，避免空闲轮询并及时处理 libssh 数据包。 */
static void wait_active(pf_ssh *s, ssh_session session)
{
    HANDLE ev[2] = { s->stop_evt, s->fwd_evt };
    socket_t fd = ssh_get_fd(session);
    fd_set set;
    struct timeval tv;

    if (WaitForMultipleObjects(2, ev, FALSE, 0) != WAIT_TIMEOUT)
        return;
    if (fd == SSH_INVALID_SOCKET) {
        Sleep(1);
        return;
    }
    FD_ZERO(&set);
    FD_SET(fd, &set);
    tv.tv_sec = 0;
    tv.tv_usec = 10000;
    select(0, &set, NULL, NULL, &tv);
}

/* 功能：最多等待指定毫秒数以响应停止或转发表变化，返回 1 表示正在停止。 */
static int wait_or_stop(pf_ssh *s, DWORD ms)
{
    HANDLE ev[2] = { s->stop_evt, s->fwd_evt };
    DWORD rc = WaitForMultipleObjects(2, ev, FALSE, ms);

    return rc == WAIT_OBJECT_0;
}

/* ------------------------------------------------------------------ */
/* helpers                                                            */
/* ------------------------------------------------------------------ */

/* 功能：为给定文件路径递归创建其父目录；路径无需父目录时直接成功。 */
static int create_parent_dir(const wchar_t *path)
{
    wchar_t dir[1024];
    wchar_t *p;
    size_t n;

    n = wcslen(path);
    if (n == 0 || n >= 1024)
        return -1;
    wcscpy(dir, path);
    p = wcsrchr(dir, L'\\');
    if (p == NULL)
        return 0;
    *p = L'\0';

    for (p = dir; *p != L'\0'; p++) {
        if (*p == L'\\' && p > dir && p[-1] != L':') {
            *p = L'\0';
            CreateDirectoryW(dir, NULL);
            *p = L'\\';
        }
    }
    CreateDirectoryW(dir, NULL);
    return 0;
}

/* 功能：根据 USERPROFILE 生成默认 OpenSSH known_hosts 路径。 */
int pf_ssh_default_known_hosts(wchar_t *dst, size_t dst_cch)
{
    wchar_t profile[512];
    DWORD n;

    if (dst == NULL || dst_cch == 0)
        return -1;
    n = GetEnvironmentVariableW(L"USERPROFILE", profile, 512);
    if (n == 0 || n >= 512)
        return -1;
    return pf_path_join(dst, dst_cch, profile, L".ssh\\known_hosts");
}

/* 功能：为 SSH 底层 TCP 套接字启用保活，并设置探测间隔。 */
static void enable_tcp_keepalive(ssh_session session)
{
    socket_t fd = ssh_get_fd(session);
    struct tcp_keepalive ka;
    DWORD ret = 0;
    BOOL on = TRUE;

    if (fd == SSH_INVALID_SOCKET)
        return;

    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, (const char *)&on, sizeof(on));

    memset(&ka, 0, sizeof(ka));
    ka.onoff = 1;
    ka.keepalivetime = 30000;    /* first probe after 30s idle */
    ka.keepaliveinterval = 5000; /* then every 5s */
    WSAIoctl(fd, SIO_KEEPALIVE_VALS, &ka, sizeof(ka), NULL, 0, &ret, NULL,
             NULL);
}

/* ------------------------------------------------------------------ */
/* authentication                                                     */
/* ------------------------------------------------------------------ */

/* 功能：使用密码响应键盘交互认证提示；返回 0 成功、-1 永久失败（不重试）、-2 暂时性错误。 */
static int auth_keyboard_interactive(ssh_session session, const char *password)
{
    int rc = ssh_userauth_kbdint(session, NULL, NULL);

    while (rc == SSH_AUTH_INFO) {
        int n = ssh_userauth_kbdint_getnprompts(session);
        int i;

        for (i = 0; i < n; i++)
            ssh_userauth_kbdint_setanswer(session, i, password);
        rc = ssh_userauth_kbdint(session, NULL, NULL);
    }

    if (rc == SSH_AUTH_SUCCESS)
        return 0;
    if (rc == SSH_AUTH_ERROR)
        return -2;
    return -1;
}

/* 功能：先尝试 SSH 密码认证，失败后再尝试单密码提示的键盘交互认证。 */
static int auth_password(ssh_session session, const char *password)
{
    int rc = ssh_userauth_password(session, NULL, password);
    int kbd;

    if (rc == SSH_AUTH_SUCCESS)
        return 0;
    if (rc == SSH_AUTH_ERROR)
        return -2;

    /* Many minimal servers disable "password" but enable
       keyboard-interactive with a single Password prompt. */
    kbd = auth_keyboard_interactive(session, password);
    if (kbd == 0)
        return 0;
    if (kbd == -2)
        return -2;
    return -1;
}

/* 功能：读取并导入私钥执行公钥认证，清除私钥文本，并填写认证错误或成功标签。 */
static int auth_publickey(pf_ssh *s, ssh_session session, char *err,
                          size_t err_cb, char *label, size_t label_cb)
{
    char *text = NULL;
    size_t len = 0;
    ssh_key key = NULL;
    int rc;

    if (s->opt.key_path[0] == L'\0') {
        snprintf(err, err_cb, "no password and no private key configured");
        return -1;
    }
    if (pf_read_text_file(s->opt.key_path, &text, &len) != 0) {
        snprintf(err, err_cb, "cannot read private key file");
        return -1;
    }

    rc = ssh_pki_import_privkey_base64(text, NULL, NULL, NULL, &key);
    SecureZeroMemory(text, len);
    free(text);
    if (rc != SSH_OK) {
        snprintf(err, err_cb,
                 "cannot parse private key (passphrase-protected keys are not "
                 "supported)");
        return -1;
    }

    rc = ssh_userauth_publickey(session, NULL, key);
    if (rc == SSH_AUTH_SUCCESS) {
        const char *type = ssh_key_type_to_char(ssh_key_type(key));
        snprintf(label, label_cb, "publickey:%s", type != NULL ? type : "key");
    }
    ssh_key_free(key);

    if (rc == SSH_AUTH_SUCCESS)
        return 0;
    if (rc == SSH_AUTH_ERROR) {
        snprintf(err, err_cb, "auth error: %s", ssh_get_error(session));
        return -2;
    }
    snprintf(err, err_cb, "public key rejected by server");
    return -1;
}

/* 功能：根据配置选择密码认证或公钥认证。 */
static int authenticate(pf_ssh *s, ssh_session session, char *err,
                        size_t err_cb, char *label, size_t label_cb)
{
    if (s->opt.password != NULL && s->opt.password[0] != '\0') {
        snprintf(label, label_cb, "password");
        return auth_password(session, s->opt.password);
    }
    return auth_publickey(s, session, err, err_cb, label, label_cb);
}

/* ------------------------------------------------------------------ */
/* connection attempt                                                 */
/* ------------------------------------------------------------------ */

/* 功能：缓存已协商会话的主机密钥指纹、认证方式、密钥交换算法和入站加密算法，供 pf_ssh_get_info 查询。 */
static void capture_session_info(pf_ssh *s, ssh_session session,
                                 const char *auth)
{
    ssh_key key = NULL;
    unsigned char *hash = NULL;
    size_t hash_len = 0;
    char fp[sizeof(s->hostkey_fp)] = "";
    char kex[sizeof(s->kex)] = "";
    char cipher[sizeof(s->cipher)] = "";
    const char *value;

    if (ssh_get_server_publickey(session, &key) == SSH_OK) {
        if (ssh_get_publickey_hash(key, SSH_PUBLICKEY_HASH_SHA256, &hash,
                                   &hash_len) == SSH_OK) {
            char *hex = ssh_get_hexa(hash, hash_len);
            if (hex != NULL) {
                snprintf(fp, sizeof(fp), "SHA256 %s", hex);
                ssh_string_free_char(hex);
            }
            ssh_clean_pubkey_hash(&hash);
        }
        ssh_key_free(key);
    }

    value = ssh_get_kex_algo(session);
    if (value != NULL)
        snprintf(kex, sizeof(kex), "%s", value);
    value = ssh_get_cipher_in(session);
    if (value != NULL)
        snprintf(cipher, sizeof(cipher), "%s", value);

    EnterCriticalSection(&s->lock);
    snprintf(s->hostkey_fp, sizeof(s->hostkey_fp), "%s", fp);
    snprintf(s->auth, sizeof(s->auth), "%s", auth);
    snprintf(s->kex, sizeof(s->kex), "%s", kex);
    snprintf(s->cipher, sizeof(s->cipher), "%s", cipher);
    s->connected_at = 0;
    LeaveCriticalSection(&s->lock);
}

/* 功能：执行一次 SSH 连接、主机密钥校验及认证；返回 0 就绪、-1 致命错误、
   -2 暂时性错误，失败时填写 err。 */
static int connect_once(pf_ssh *s, ssh_session *out, char *err, size_t err_cb)
{
    ssh_session session;
    unsigned int port;
    int rc, verbosity = SSH_LOG_NOLOG, process_config = 0;
    long timeout = s->opt.connect_timeout_s != 0
                           ? s->opt.connect_timeout_s
                           : 10;
    char *known_hosts = NULL;
    char auth_label[40] = "";
    enum ssh_known_hosts_e known;

    *out = NULL;

    session = ssh_new();
    if (session == NULL) {
        snprintf(err, err_cb, "out of memory");
        return -1;
    }

    port = s->opt.port != 0 ? s->opt.port : 22;
    ssh_options_set(session, SSH_OPTIONS_HOST, s->opt.host);
    ssh_options_set(session, SSH_OPTIONS_PORT, &port);
    ssh_options_set(session, SSH_OPTIONS_USER, s->opt.user);
    ssh_options_set(session, SSH_OPTIONS_LOG_VERBOSITY, &verbosity);
    ssh_options_set(session, SSH_OPTIONS_PROCESS_CONFIG, &process_config);
    ssh_options_set(session, SSH_OPTIONS_TIMEOUT, &timeout);

    if (s->opt.known_hosts[0] != L'\0') {
        known_hosts = pf_wide_to_acp_dup(s->opt.known_hosts);
        if (known_hosts != NULL) {
            create_parent_dir(s->opt.known_hosts);
            ssh_options_set(session, SSH_OPTIONS_KNOWNHOSTS, known_hosts);
        }
    }

    set_state(s, PF_SSH_CONNECTING, "connecting to %s:%u", s->opt.host, port);
    rc = ssh_connect(session);
    free(known_hosts);
    if (rc != SSH_OK) {
        snprintf(err, err_cb, "connect failed: %s", ssh_get_error(session));
        ssh_free(session);
        return -2;
    }

    enable_tcp_keepalive(session);

    known = ssh_session_is_known_server(session);
    if (known == SSH_KNOWN_HOSTS_CHANGED || known == SSH_KNOWN_HOSTS_OTHER) {
        char *b64 = NULL;
        ssh_key key = NULL;

        if (ssh_get_server_publickey(session, &key) == SSH_OK)
            ssh_pki_export_pubkey_base64(key, &b64);
        snprintf(err, err_cb,
                 "host key for %s:%u changed (now %s); refusing to connect",
                 s->opt.host, port, b64 != NULL ? b64 : "unknown");
        if (b64 != NULL)
            ssh_string_free_char(b64);
        if (key != NULL)
            ssh_key_free(key);
        ssh_disconnect(session);
        ssh_free(session);
        return -1;
    }

    if (known == SSH_KNOWN_HOSTS_UNKNOWN || known == SSH_KNOWN_HOSTS_NOT_FOUND) {
        /* Trust on first use, and record it so a later change is detected. */
        pf_log_write(PF_LOG_WARN, "ssh: new host key for %s:%u, trusting",
                     s->opt.host, port);
        if (ssh_session_update_known_hosts(session) != SSH_OK)
            pf_log_write(PF_LOG_WARN, "ssh: could not write known_hosts: %s",
                         ssh_get_error(session));
    } else if (known == SSH_KNOWN_HOSTS_ERROR) {
        snprintf(err, err_cb, "known_hosts error: %s",
                 ssh_get_error(session));
        ssh_disconnect(session);
        ssh_free(session);
        return -1;
    }

    set_state(s, PF_SSH_AUTHENTICATING, "authenticating as %s", s->opt.user);
    rc = authenticate(s, session, err, err_cb, auth_label,
                      sizeof(auth_label));
    if (rc != 0) {
        if (err[0] == '\0') {
            if (rc == -2)
                snprintf(err, err_cb, "authentication error: %s",
                         ssh_get_error(session));
            else
                snprintf(err, err_cb,
                         "authentication denied (password or key rejected)");
        }
        ssh_disconnect(session);
        ssh_free(session);
        return rc;
    }

    *out = session;
    capture_session_info(s, session, auth_label);
    return 0;
}

/* ------------------------------------------------------------------ */
/* forwards                                                           */
/* ------------------------------------------------------------------ */

/* 功能：请求远端转发监听并返回实际绑定端口，处理非阻塞重试、停止和超时。 */
static int request_forward(pf_ssh *s, ssh_session session,
                           const pf_ssh_forward *fw, unsigned *bound)
{
    int rc, port = 0;
    DWORD start = GetTickCount();

    do {
        if (handle_messages(s, session) != 0)
            return -1;
        rc = ssh_channel_listen_forward(session, fw->address, fw->port, &port);
        if (rc != SSH_AGAIN)
            break;
        if (stop_requested(s) || GetTickCount() - start >= 10000)
            return -1;
        wait_or_stop(s, 10);
    } while (1);
    if (rc != SSH_OK)
        return -1;
    if (fw->port != 0)
        port = fw->port;
    if (port <= 0 || port > 65535)
        return -1;
    *bound = (unsigned)port;
    return 0;
}

/* 功能：取消指定远端转发监听，在非阻塞重试期间处理消息并响应停止和超时。 */
static int cancel_forward(pf_ssh *s, ssh_session session,
                          const char *address, unsigned port)
{
    DWORD start = GetTickCount();
    int rc;

    do {
        if (handle_messages(s, session) != 0)
            return -1;
        rc = ssh_channel_cancel_forward(session, address, (int)port);
        if (rc != SSH_AGAIN)
            return rc == SSH_OK ? 0 : -1;
        if (stop_requested(s) || GetTickCount() - start >= 10000)
            return -1;
        wait_or_stop(s, 10);
    } while (1);
}

/* 功能：取消当前会话全部已绑定的远端转发，并清空绑定端口记录。 */
static void cancel_forwards(ssh_session session, pf_ssh *s)
{
    unsigned i;

    for (i = 0; i < s->forward_count; i++) {
        if (s->bound[i] != 0)
            cancel_forward(s, session, s->forwards[i].address, s->bound[i]);
        s->bound[i] = 0;
    }
}

/* 功能：在活动会话上绑定或重新绑定 fw；遇到首个失败即取消此前已绑定项并返回 -1。 */
static int bind_forwards(pf_ssh *s, ssh_session session,
                         const pf_ssh_forward *fw, unsigned count,
                         unsigned *bound)
{
    unsigned i;

    (void)s;
    for (i = 0; i < count; i++) {
        bound[i] = 0;
        if (request_forward(s, session, &fw[i], &bound[i]) != 0) {
            pf_log_write(PF_LOG_ERROR, "ssh: forward %s:%u failed: %s",
                         fw[i].address, (unsigned)fw[i].port,
                         ssh_get_error(session));
            while (i-- > 0) {
                if (bound[i] != 0)
                    cancel_forward(s, session, fw[i].address, bound[i]);
                bound[i] = 0;
            }
            return -1;
        }
        pf_log_write(PF_LOG_INFO, "ssh: remote forward %s:%u active",
                     fw[i].address, (unsigned)bound[i]);
    }
    return 0;
}

/* 功能：根据服务器发起通道的目标端口查找所属转发规则，未匹配时返回 -1。 */
static int rule_of_port(pf_ssh *s, unsigned port)
{
    unsigned i;

    for (i = 0; i < s->forward_count; i++) {
        if (s->bound[i] == port)
            return (int)i;
    }
    /* Some servers report the originally requested port. */
    for (i = 0; i < s->forward_count; i++) {
        if (s->forwards[i].port != 0 && s->forwards[i].port == port)
            return (int)i;
    }
    return -1;
}

/* 功能：处理入站 SSH 数据包和服务器消息，接受匹配规则的转发通道并默认回复其他请求；
   同时推动非阻塞输出缓冲区刷新。 */
static int handle_messages(pf_ssh *s, ssh_session session)
{
    int guard = 0;
    ssh_message msg;

    while (guard++ < 64 && (msg = ssh_message_get(session)) != NULL) {
        int handled = 0;

        if (ssh_message_type(msg) == SSH_REQUEST_CHANNEL_OPEN &&
            ssh_message_subtype(msg) == SSH_CHANNEL_FORWARDED_TCPIP) {
            int rule = rule_of_port(
                s, (unsigned)ssh_message_channel_request_open_destination_port(
                       msg));
            if (rule >= 0) {
                ssh_channel ch = ssh_message_channel_request_open_reply_accept(
                    msg);
                if (ch != NULL) {
                    pf_ssh_channel_prepare(ch);
                    emit(s, PF_SSH_EV_CHANNEL, (unsigned)rule, 0, ch, NULL);
                    handled = 1;
                }
            }
        }
        if (!handled)
            ssh_message_reply_default(msg);
        ssh_message_free(msg);
    }
    return ssh_is_connected(session) ? 0 : -1;
}

/* 功能：在会话线程驱动消息、命令、终端和直连通道，维护保活并增量更新远端监听。 */
static void session_loop(pf_ssh *s, ssh_session session)
{
    DWORD last_keepalive = GetTickCount();
    DWORD control_started = 0;
    unsigned ka = s->opt.keepalive_ms != 0 ? s->opt.keepalive_ms : 15000;
    pf_ssh_forward fw[PF_SSH_MAX_FORWARDS];
    unsigned bound[PF_SSH_MAX_FORWARDS] = {0};
    unsigned count = 0, index = 0;
    int retained[PF_SSH_MAX_FORWARDS] = {0};
    int phase = 0;

    while (!stop_requested(s) && ssh_is_connected(session)) {
        int rc;
        int live = 0;

        if (handle_messages(s, session) != 0)
            break;
        progress_exec(s, session);
        progress_shell(s, session);
        progress_direct(s, session);
        if (s->cb.on_tick != NULL)
            live = s->cb.on_tick(s->ctx);

        if (GetTickCount() - last_keepalive >= ka) {
            last_keepalive = GetTickCount();
            rc = ssh_send_keepalive(session);
            if (rc != SSH_OK && rc != SSH_AGAIN)
                break;
        }
        if (phase == 0) {
            EnterCriticalSection(&s->lock);
            if (s->forward_table_dirty) {
                count = s->pending_count;
                memcpy(fw, s->pending, count * sizeof(*fw));
                s->forward_table_dirty = 0;
                memset(retained, 0, sizeof(retained));
                memset(bound, 0, sizeof(bound));
                /* Match existing listeners one-to-one, including ephemeral
                   requests. Only removed/redefined listeners are cancelled. */
                for (unsigned n = 0; n < count; n++) {
                    for (unsigned old = 0; old < s->forward_count; old++) {
                        if (!retained[old] && s->bound[old] != 0 &&
                            fw[n].port == s->forwards[old].port &&
                            strcmp(fw[n].address, s->forwards[old].address) == 0) {
                            retained[old] = 1;
                            bound[n] = s->bound[old];
                            break;
                        }
                    }
                }
                phase = 1;
                index = 0;
                control_started = GetTickCount();
            }
            LeaveCriticalSection(&s->lock);
        }
        if (phase != 0 && GetTickCount() - control_started >= 10000)
            goto forward_failed;
        if (phase == 1) {
            while (index < s->forward_count &&
                   (retained[index] || s->bound[index] == 0))
                index++;
            if (index < s->forward_count) {
                rc = ssh_channel_cancel_forward(session,
                        s->forwards[index].address, (int)s->bound[index]);
                if (rc == SSH_OK) {
                    s->bound[index++] = 0;
                    control_started = GetTickCount();
                } else if (rc != SSH_AGAIN) {
                    goto forward_failed;
                }
            } else {
                phase = 2;
                index = 0;
                /* Publish retained listeners at their new table indices. */
                s->forward_count = count;
                memcpy(s->forwards, fw, count * sizeof(*fw));
                memcpy(s->bound, bound, sizeof(s->bound));
                for (unsigned n = 0; n < count; n++) {
                    if (bound[n] != 0)
                        emit(s, PF_SSH_EV_FORWARD_BOUND, n, bound[n], NULL, NULL);
                }
            }
        }
        if (phase == 2) {
            while (index < count && bound[index] != 0)
                index++;
            if (index < count) {
                int port = 0;
                rc = ssh_channel_listen_forward(session, fw[index].address,
                                                 fw[index].port, &port);
                if (rc == SSH_OK) {
                    if (fw[index].port != 0)
                        port = fw[index].port;
                    if (port <= 0 || port > 65535)
                        goto forward_failed;
                    bound[index] = s->bound[index] = (unsigned)port;
                    emit(s, PF_SSH_EV_FORWARD_BOUND, index, bound[index], NULL, NULL);
                    index++;
                    control_started = GetTickCount();
                } else if (rc != SSH_AGAIN) {
                    if (!ssh_is_connected(session))
                        goto forward_failed;
                    /* A refused listener is a rule failure, not a reason to
                       tear down the authenticated SSH session. */
                    emit(s, PF_SSH_EV_FORWARD_FAIL, index, 0, NULL,
                         "updated listener was refused; SSH connection retained");
                    index++;
                    control_started = GetTickCount();
                }
            } else {
                phase = 0;
            }
        }
        /* Calling ssh_message_get drains incoming packets and drives libssh's
           nonblocking out-buffer flush; without it a live relay stalls at a
           fixed rate even though the writer keeps succeeding. */
        if (live > 0) {
            ssh_message pending = ssh_message_get(session);
            if (pending != NULL) {
                ssh_message_reply_default(pending);
                ssh_message_free(pending);
            }
        }
        if (live > 0)
            wait_active(s, session);
        else
            wait_or_stop(s, 20);
    }
    return;
forward_failed:
    emit(s, PF_SSH_EV_FORWARD_FAIL, 0, 0, NULL,
         "updated forwards could not be bound");
}

/* 功能：作为 SSH 会话线程入口执行连接、转发服务、资源清理及指数退避重连；
   配置独占服务时认证后交由该服务运行，不进入转发或重连循环。 */
static unsigned __stdcall session_thread(void *arg)
{
    pf_ssh *s = arg;
    int backoff_ms = 1000;
    int fatal = 0;

    while (!stop_requested(s)) {
        ssh_session session = NULL;
        pf_ssh_forward fw[PF_SSH_MAX_FORWARDS];
        unsigned bound[PF_SSH_MAX_FORWARDS];
        unsigned count, i;
        char err[512] = "";
        int rc;

        rc = connect_once(s, &session, err, sizeof(err));
        if (rc == -1) {
            set_state(s, PF_SSH_FATAL, "%s", err);
            fatal = 1;
            break;
        }
        if (rc == -2) {
            set_state(s, PF_SSH_RETRYING, "%s", err);
            emit(s, PF_SSH_EV_CONNECT_FAIL, 0, 0, NULL, err);
            if (wait_or_stop(s, (DWORD)backoff_ms))
                break;
            backoff_ms *= 2;
            if (backoff_ms > 60000)
                backoff_ms = 60000;
            continue;
        }

        if (s->cb.run_service != NULL) {
            set_state(s, PF_SSH_READY, "authenticated");
            s->cb.run_service(session, s->stop_evt, s->ctx);
            ssh_disconnect(session);
            ssh_free(session);
            break;
        }

        ssh_set_blocking(session, 0);

        EnterCriticalSection(&s->lock);
        count = s->pending_count;
        memcpy(fw, s->pending, count * sizeof(*fw));
        s->forward_table_dirty = 0;
        LeaveCriticalSection(&s->lock);

        if (bind_forwards(s, session, fw, count, bound) != 0) {
            if (s->cb.on_session_closing != NULL)
                s->cb.on_session_closing(s->ctx);
            ssh_disconnect(session);
            ssh_free(session);
            set_state(s, PF_SSH_FATAL, "a remote forward could not be bound");
            emit(s, PF_SSH_EV_FORWARD_FAIL, 0, 0, NULL,
                 "a remote forward could not be bound");
            fatal = 1;
            break;
        }

        EnterCriticalSection(&s->lock);
        memcpy(s->forwards, fw, count * sizeof(*fw));
        memcpy(s->bound, bound, count * sizeof(*bound));
        s->forward_count = count;
        LeaveCriticalSection(&s->lock);

        backoff_ms = 1000;
        set_state(s, PF_SSH_READY, "connected to %s:%u", s->opt.host,
                  (unsigned)(s->opt.port != 0 ? s->opt.port : 22));
        for (i = 0; i < count; i++)
            emit(s, PF_SSH_EV_FORWARD_BOUND, i, bound[i], NULL, NULL);

        session_loop(s, session);

        EnterCriticalSection(&s->lock);
        s->state = PF_SSH_RETRYING;
        LeaveCriticalSection(&s->lock);
        cancel_exec(s);
        if (s->shell_channel != NULL) {
            if (s->shell_state != NULL)
                s->shell_state("SSH 会话断开，远端 shell 已结束",
                               s->shell_opaque);
            pf_ssh_channel_free(s->shell_channel);
            s->shell_channel = NULL;
        }
        EnterCriticalSection(&s->lock);
        s->shell_opening = 0;
        s->shell_started = 0;
        s->shell_start_requested = 0;
        s->shell_interrupt_requested = 0;
        s->shell_phase = 0;
        s->shell_input_len = 0;
        LeaveCriticalSection(&s->lock);
        cancel_direct(s);
        if (s->cb.on_session_closing != NULL)
            s->cb.on_session_closing(s->ctx);

        cancel_forwards(session, s);
        ssh_disconnect(session);
        ssh_free(session);

        if (!stop_requested(s)) {
            set_state(s, PF_SSH_RETRYING, "connection lost");
            if (wait_or_stop(s, (DWORD)backoff_ms))
                break;
            backoff_ms *= 2;
            if (backoff_ms > 60000)
                backoff_ms = 60000;
        }
    }

    if (!fatal)
        set_state(s, PF_SSH_STOPPED, "stopped");
    return 0;
}

/* ------------------------------------------------------------------ */
/* direct channels (SOCKS5)                                           */
/* ------------------------------------------------------------------ */

/* 功能：发布携带请求令牌的直连通道结果，无回调时释放已打开的通道。 */
static void emit_direct(pf_ssh *s, void *token, ssh_channel ch)
{
    pf_ssh_event ev;
    pf_ssh_callbacks cb;

    EnterCriticalSection(&s->lock);
    cb = s->cb;
    LeaveCriticalSection(&s->lock);
    if (cb.on_event == NULL) {
        if (ch != NULL)
            pf_ssh_channel_free(ch);
        return;
    }
    memset(&ev, 0, sizeof(ev));
    ev.type = PF_SSH_EV_DIRECT;
    ev.channel = ch;
    ev.token = token;
    cb.on_event(&ev, s->ctx);
}

/* 功能：完成直连请求并通知回调，回调返回后释放请求、减少计数并按需发出空闲信号。 */
static void finish_direct(pf_ssh *s, direct_req *r, ssh_channel channel)
{
    if (channel != NULL)
        pf_ssh_channel_prepare(channel);
    emit_direct(s, r->token, channel);
    free(r->host);
    free(r);
    /* Outstanding includes callback execution: cancellation callers may release
       their tokens only after the last callback has returned. */
    EnterCriticalSection(&s->lock);
    s->direct_count--;
    if (s->direct_count == 0 && s->direct_idle != NULL)
        SetEvent(s->direct_idle);
    LeaveCriticalSection(&s->lock);
}

/* 功能：在会话线程中逐个打开 direct-tcpip 通道；等待服务器的
   CHANNEL_OPEN_CONFIRMATION 时，libssh 返回 SSH_AGAIN。 */
static void progress_direct(pf_ssh *s, ssh_session session)
{
    direct_req *r = s->active_direct;
    int rc;

    if (InterlockedCompareExchange(&s->direct_cancel, 0, 0) != 0) {
        cancel_direct(s);
        InterlockedExchange(&s->direct_cancel, 0);
        return;
    }

    if (r == NULL) {
        EnterCriticalSection(&s->lock);
        r = s->direct_head;
        if (r != NULL) {
            s->direct_head = r->next;
            if (s->direct_head == NULL)
                s->direct_tail = NULL;
        }
        LeaveCriticalSection(&s->lock);
        if (r == NULL)
            return;
        s->active_direct = r;
        r->started = GetTickCount();
        r->channel = ssh_channel_new(session);
        if (r->channel == NULL)
            goto failed;
    }
    if (GetTickCount() - r->started >= PF_DIRECT_DEADLINE_MS)
        goto failed;
    rc = ssh_channel_open_forward(r->channel, r->host, r->port,
                                  "127.0.0.1", 0);
    if (rc == SSH_AGAIN)
        return;
    if (rc != SSH_OK)
        goto failed;
    s->active_direct = NULL;
    finish_direct(s, r, r->channel);
    return;
failed:
    s->active_direct = NULL;
    if (r->channel != NULL) {
        ssh_channel_free(r->channel);
        r->channel = NULL;
    }
    finish_direct(s, r, NULL);
}

/* 功能：取消活动及排队中的直连请求，释放通道并逐一回调空通道结果。 */
static void cancel_direct(pf_ssh *s)
{
    direct_req *r, *next;

    if (s->active_direct != NULL) {
        direct_req *active = s->active_direct;

        s->active_direct = NULL;
        if (active->channel != NULL) {
            ssh_channel_free(active->channel);
            active->channel = NULL;
        }
        finish_direct(s, active, NULL);
    }
    EnterCriticalSection(&s->lock);
    r = s->direct_head;
    s->direct_head = s->direct_tail = NULL;
    LeaveCriticalSection(&s->lock);
    while (r != NULL) {
        next = r->next;
        finish_direct(s, r, NULL);
        r = next;
    }
}

/* ------------------------------------------------------------------ */
/* exec                                                               */
/* ------------------------------------------------------------------ */

/* 功能：驱动持久交互终端的启动、输入输出、调整尺寸、中断和断开；终端由会话线程独占，
   写入有界且逐步排出，避免繁忙终端阻塞转发或保活。 */
static void progress_shell(pf_ssh *s, ssh_session session)
{
    int rc;

    EnterCriticalSection(&s->lock);
    if (s->shell_channel == NULL && s->shell_start_requested &&
        !s->shell_opening) {
        s->shell_start_requested = 0;
        LeaveCriticalSection(&s->lock);
        s->shell_channel = ssh_channel_new(session);
        if (s->shell_channel == NULL)
            return;
        s->shell_opening = 1;
        s->shell_phase = 0;
    } else {
        LeaveCriticalSection(&s->lock);
    }
    if (s->shell_channel == NULL)
        return;
    if (s->shell_phase == 0) {
        rc = ssh_channel_open_session(s->shell_channel);
        if (rc == SSH_AGAIN)
            return;
        if (rc != SSH_OK)
            goto fail;
        s->shell_phase = 1;
    }
    if (s->shell_phase == 1) {
        rc = ssh_channel_request_pty_size(s->shell_channel, "xterm-256color",
                                          (int)s->shell_cols,
                                          (int)s->shell_rows);
        if (rc == SSH_AGAIN)
            return;
        if (rc != SSH_OK)
            goto fail;
        s->shell_phase = 2;
    }
    if (s->shell_phase == 2) {
        rc = ssh_channel_request_shell(s->shell_channel);
        if (rc == SSH_AGAIN)
            return;
        if (rc != SSH_OK)
            goto fail;
        s->shell_phase = 3;
        s->shell_opening = 0;
        EnterCriticalSection(&s->lock);
        s->shell_started = 1;
        LeaveCriticalSection(&s->lock);
        s->shell_last_activity = GetTickCount64();
    }
    if (!s->shell_started)
        return;
    EnterCriticalSection(&s->lock);
    if (s->shell_resize_requested && s->shell_started) {
        unsigned cols = s->shell_cols;
        unsigned rows = s->shell_rows;
        s->shell_resize_requested = 0;
        LeaveCriticalSection(&s->lock);
        rc = ssh_channel_change_pty_size(s->shell_channel, (int)cols,
                                         (int)rows);
        if (rc != SSH_OK) {
            EnterCriticalSection(&s->lock);
            s->shell_resize_requested = 1;
            LeaveCriticalSection(&s->lock);
            return;
        }
    } else {
        LeaveCriticalSection(&s->lock);
    }
    EnterCriticalSection(&s->lock);
    if (s->shell_interrupt_requested) {
        s->shell_interrupt_requested = 0;
        LeaveCriticalSection(&s->lock);
        static const char interrupt = 3;
        rc = ssh_channel_write(s->shell_channel, &interrupt, 1);
        if (rc <= 0) {
            EnterCriticalSection(&s->lock);
            s->shell_interrupt_requested = 1;
            LeaveCriticalSection(&s->lock);
        }
    } else {
        LeaveCriticalSection(&s->lock);
    }
    EnterCriticalSection(&s->lock);
    if (s->shell_input_len != 0) {
        size_t input_len = s->shell_input_len;
        char input[4096];
        memcpy(input, s->shell_input, input_len);
        LeaveCriticalSection(&s->lock);
        rc = ssh_channel_write(s->shell_channel, input, (uint32_t)input_len);
        if (rc > 0) {
            s->shell_last_activity = GetTickCount64();
            EnterCriticalSection(&s->lock);
            if ((size_t)rc <= s->shell_input_len) {
                memmove(s->shell_input, s->shell_input + rc,
                        s->shell_input_len - (size_t)rc);
                s->shell_input_len -= (size_t)rc;
            }
            LeaveCriticalSection(&s->lock);
        }
    } else {
        LeaveCriticalSection(&s->lock);
    }
    for (unsigned i = 0; i < 8; i++) {
        char output[2048];
        rc = ssh_channel_read_nonblocking(s->shell_channel, output,
                                           sizeof(output), 0);
        if (rc == SSH_ERROR)
            goto fail;
        if (rc <= 0)
            break;
        s->shell_last_activity = GetTickCount64();
        if (s->shell_output != NULL)
            s->shell_output(output, (size_t)rc, s->shell_opaque);
    }
    if (ssh_channel_is_eof(s->shell_channel)) {
        s->shell_report_disconnect = 1;
        goto disconnected;
    }
    if (GetTickCount64() - s->shell_last_activity >=
        PF_SHELL_IDLE_TIMEOUT_MS) {
        s->shell_report_disconnect = 2;
        goto disconnected;
    }
    return;
fail:
    s->shell_report_disconnect = 3;
disconnected:
    {
        const char *reason = s->shell_report_disconnect == 1
                                 ? "远端 shell 已关闭"
                                 : s->shell_report_disconnect == 2
                                       ? "终端空闲 10 分钟，shell 已断开"
                                       : "远端 shell 通道异常断开";
        if (s->shell_state != NULL)
            s->shell_state(reason, s->shell_opaque);
    }
    s->shell_report_disconnect = 0;
    pf_ssh_channel_free(s->shell_channel);
    s->shell_channel = NULL;
    s->shell_opening = 0;
    EnterCriticalSection(&s->lock);
    s->shell_started = 0;
    s->shell_start_requested = 0;
    s->shell_interrupt_requested = 0;
    s->shell_phase = 0;
    s->shell_input_len = 0;
    LeaveCriticalSection(&s->lock);
}

/* 功能：释放命令通道、更新未完成请求计数，并在会话线程调用完成回调后清除命令和请求内存。 */
static void finish_exec(pf_ssh *s, exec_req *r, int status)
{
    if (r->channel != NULL)
        pf_ssh_channel_free(r->channel);
    r->output[r->output_len] = '\0';
    EnterCriticalSection(&s->lock);
    s->exec_count--;
    LeaveCriticalSection(&s->lock);
    if (r->cb != NULL)
        r->cb(status, r->output, r->opaque);
    SecureZeroMemory(r->command, strlen(r->command));
    free(r->command);
    free(r);
}

/* 功能：取消所有排队及活动中的远程命令，并以失败状态完成各请求。 */
static void cancel_exec(pf_ssh *s)
{
    exec_req *r, *next;

    EnterCriticalSection(&s->lock);
    r = s->exec_head;
    s->exec_head = s->exec_tail = NULL;
    LeaveCriticalSection(&s->lock);
    if (s->active_exec != NULL) {
        finish_exec(s, s->active_exec, -1);
        s->active_exec = NULL;
    }
    while (r != NULL) {
        next = r->next;
        finish_exec(s, r, -1);
        r = next;
    }
}

/* 功能：在会话线程逐步执行一项排队命令，限时读取输出并取得远端退出状态。 */
static void progress_exec(pf_ssh *s, ssh_session session)
{
    exec_req *r = s->active_exec;
    int rc, status = -2;

    if (r == NULL) {
        EnterCriticalSection(&s->lock);
        r = s->exec_head;
        if (r != NULL) {
            s->exec_head = r->next;
            if (s->exec_head == NULL)
                s->exec_tail = NULL;
        }
        LeaveCriticalSection(&s->lock);
        if (r == NULL)
            return;
        s->active_exec = r;
        r->started = GetTickCount();
        r->channel = ssh_channel_new(session);
        if (r->channel == NULL)
            goto done;
    }
    if (GetTickCount() - r->started >= PF_EXEC_DEADLINE_MS) {
        status = -3;
        goto done;
    }
    if (r->phase == 0) {
        rc = ssh_channel_open_session(r->channel);
        if (rc == SSH_AGAIN)
            return;
        if (rc != SSH_OK)
            goto done;
        r->phase = 1;
    }
    if (r->phase == 1) {
        rc = ssh_channel_request_exec(r->channel, r->command);
        if (rc == SSH_AGAIN)
            return;
        if (rc != SSH_OK)
            goto done;
        r->phase = 2;
    }
    /* Bound each tick, even if the peer sends output continuously. */
    for (int stream = 0; stream < 2; stream++) {
        for (int i = 0; i < 8; i++) {
            char buf[512];
            rc = ssh_channel_read_nonblocking(r->channel, buf, sizeof(buf), stream);
            if (rc == SSH_ERROR)
                goto done;
            if (rc <= 0)
                break;
            if (stream == 0) {
                size_t take = (size_t)rc;
                if (take > PF_EXEC_OUTPUT_MAX - r->output_len)
                    take = PF_EXEC_OUTPUT_MAX - r->output_len;
                memcpy(r->output + r->output_len, buf, take);
                r->output_len += take;
            }
        }
    }
    if (!ssh_channel_is_eof(r->channel) ||
        ssh_channel_poll(r->channel, 0) > 0 ||
        ssh_channel_poll(r->channel, 1) > 0)
        return;
    {
        uint32_t code = 0;
        rc = ssh_channel_get_exit_state(r->channel, &code, NULL, NULL);
        if (rc == SSH_AGAIN)
            return;
        status = rc == SSH_OK ? (int)code : -2;
    }
done:
    s->active_exec = NULL;
    finish_exec(s, r, status);
}

/* 功能：请求在会话线程启动持久 shell，并登记终端输出及状态回调。 */
int pf_ssh_shell_start(pf_ssh *s, pf_ssh_shell_output_cb cb, void *opaque,
                       pf_ssh_shell_state_cb state_cb)
{
    if (s == NULL)
        return -1;
    EnterCriticalSection(&s->lock);
    if (s->state != PF_SSH_READY || stop_requested(s)) {
        LeaveCriticalSection(&s->lock);
        return -1;
    }
    s->shell_output = cb;
    s->shell_state = state_cb;
    s->shell_opaque = opaque;
    if (s->shell_channel == NULL && !s->shell_opening)
        s->shell_start_requested = 1;
    LeaveCriticalSection(&s->lock);
    SetEvent(s->fwd_evt);
    return 0;
}

/* 功能：线程安全地查询持久 shell 是否已启动。 */
int pf_ssh_shell_is_started(pf_ssh *s)
{
    int started;
    if (s == NULL)
        return 0;
    EnterCriticalSection(&s->lock);
    started = s->shell_started;
    LeaveCriticalSection(&s->lock);
    return started;
}

/* 功能：将终端输入追加到有界缓冲区，唤醒会话线程异步写入远端。 */
int pf_ssh_shell_write(pf_ssh *s, const char *input, size_t length)
{
    if (s == NULL || input == NULL || length == 0)
        return -1;
    EnterCriticalSection(&s->lock);
    if (s->state != PF_SSH_READY || stop_requested(s) ||
        length > sizeof(s->shell_input) - s->shell_input_len) {
        LeaveCriticalSection(&s->lock);
        return -1;
    }
    memcpy(s->shell_input + s->shell_input_len, input, length);
    s->shell_input_len += length;
    LeaveCriticalSection(&s->lock);
    SetEvent(s->fwd_evt);
    return 0;
}

/* 功能：设置远端终端尺寸并唤醒会话线程应用调整。 */
int pf_ssh_shell_resize(pf_ssh *s, unsigned cols, unsigned rows)
{
    if (s == NULL || cols == 0 || rows == 0 || cols > 1000 || rows > 1000)
        return -1;
    EnterCriticalSection(&s->lock);
    if (s->state != PF_SSH_READY || stop_requested(s)) {
        LeaveCriticalSection(&s->lock);
        return -1;
    }
    s->shell_cols = cols;
    s->shell_rows = rows;
    s->shell_resize_requested = 1;
    LeaveCriticalSection(&s->lock);
    SetEvent(s->fwd_evt);
    return 0;
}

/* 功能：请求会话线程向远端 shell 发送 Ctrl-C 中断字符。 */
int pf_ssh_shell_interrupt(pf_ssh *s)
{
    if (s == NULL)
        return -1;
    EnterCriticalSection(&s->lock);
    if (s->state != PF_SSH_READY || stop_requested(s)) {
        LeaveCriticalSection(&s->lock);
        return -1;
    }
    s->shell_interrupt_requested = 1;
    LeaveCriticalSection(&s->lock);
    SetEvent(s->fwd_evt);
    return 0;
}

/* 功能：将远程命令加入有界队列，由会话线程异步执行并通过回调返回结果。 */
int pf_ssh_exec(pf_ssh *s, const char *command, pf_ssh_exec_cb cb,
                void *opaque)
{
    exec_req *r;

    if (s == NULL || command == NULL || strlen(command) > 4096)
        return -1;
    r = calloc(1, sizeof(*r));
    if (r == NULL)
        return -1;
    r->command = pf_utf8_dup(command);
    if (r->command == NULL) {
        free(r);
        return -1;
    }
    r->cb = cb;
    r->opaque = opaque;
    EnterCriticalSection(&s->lock);
    if (s->state != PF_SSH_READY || stop_requested(s) || s->exec_count >= PF_EXEC_MAX) {
        LeaveCriticalSection(&s->lock);
        free(r->command);
        free(r);
        return -1;
    }
    if (s->exec_tail != NULL)
        s->exec_tail->next = r;
    else
        s->exec_head = r;
    s->exec_tail = r;
    s->exec_count++;
    LeaveCriticalSection(&s->lock);
    SetEvent(s->fwd_evt);
    return 0;
}

/* 功能：排队请求会话线程打开指定目标的 direct-tcpip 通道，并以 token 关联完成事件。 */
int pf_ssh_direct_open(pf_ssh *s, const char *host, unsigned short port,
                       void *token)
{
    direct_req *r;

    if (s == NULL || host == NULL || host[0] == '\0' || port == 0 ||
        token == NULL || strlen(host) > 255)
        return -1;
    r = calloc(1, sizeof(*r));
    if (r == NULL)
        return -1;
    r->host = pf_utf8_dup(host);
    if (r->host == NULL) {
        free(r);
        return -1;
    }
    r->port = port;
    r->token = token;
    EnterCriticalSection(&s->lock);
    if (s->state != PF_SSH_READY || stop_requested(s) ||
        s->direct_cancel != 0 || s->direct_count >= PF_DIRECT_MAX) {
        LeaveCriticalSection(&s->lock);
        free(r->host);
        free(r);
        return -1;
    }
    if (s->direct_tail != NULL)
        s->direct_tail->next = r;
    else
        s->direct_head = r;
    s->direct_tail = r;
    s->direct_count++;
    LeaveCriticalSection(&s->lock);
    SetEvent(s->fwd_evt);
    return 0;
}

/* ------------------------------------------------------------------ */
/* public API                                                         */
/* ------------------------------------------------------------------ */

/* 功能：初始化 libssh 和会话线程资源，复制配置并启动 SSH 会话线程。 */
int pf_ssh_start(pf_ssh **out, const pf_ssh_options *opt,
                 const pf_ssh_callbacks *cb, void *ctx)
{
    pf_ssh *s;

    if (out == NULL || opt == NULL)
        return -1;
    *out = NULL;

    InitOnceExecuteOnce(&g_init_once, init_libssh, NULL, NULL);
    if (g_init_rc != 0) {
        pf_log_write(PF_LOG_ERROR, "ssh: ssh_init failed");
        return -1;
    }

    s = calloc(1, sizeof(*s));
    if (s == NULL)
        return -1;

    s->opt = *opt;
    if (opt->password != NULL && opt->password[0] != '\0') {
        s->password_owned = pf_utf8_dup(opt->password);
        if (s->password_owned == NULL) {
            free(s);
            return -1;
        }
    }
    s->opt.password = s->password_owned;
    if (s->opt.user[0] == '\0')
        strcpy(s->opt.user, "root");
    if (s->opt.known_hosts[0] == L'\0')
        pf_ssh_default_known_hosts(s->opt.known_hosts, 1024);

    if (cb != NULL)
        s->cb = *cb;
    s->ctx = ctx;
    s->state = PF_SSH_IDLE;
    s->shell_cols = 100;
    s->shell_rows = 30;
    InitializeCriticalSection(&s->lock);

    s->stop_evt = CreateEventW(NULL, TRUE, FALSE, NULL);
    s->fwd_evt = CreateEventW(NULL, FALSE, FALSE, NULL);
    s->direct_idle = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (s->stop_evt == NULL || s->fwd_evt == NULL || s->direct_idle == NULL)
        goto fail;

    s->thread = (HANDLE)_beginthreadex(NULL, 0, session_thread, s, 0, NULL);
    if (s->thread == NULL)
        goto fail;

    *out = s;
    return 0;

fail:
    if (s->stop_evt != NULL)
        CloseHandle(s->stop_evt);
    if (s->fwd_evt != NULL)
        CloseHandle(s->fwd_evt);
    if (s->direct_idle != NULL)
        CloseHandle(s->direct_idle);
    DeleteCriticalSection(&s->lock);
    if (s->password_owned != NULL) {
        SecureZeroMemory(s->password_owned, strlen(s->password_owned));
        free(s->password_owned);
    }
    free(s);
    return -1;
}

/* 功能：更新待应用的远端转发表并唤醒会话线程异步调整监听。 */
int pf_ssh_set_forwards(pf_ssh *s, const pf_ssh_forward *fw, unsigned count)
{
    if (s == NULL || (count > 0 && fw == NULL) || count > PF_SSH_MAX_FORWARDS)
        return -1;
    for (unsigned i = 0; i < count; i++) {
        if (memchr(fw[i].address, '\0', sizeof(fw[i].address)) == NULL)
            return -1;
    }

    EnterCriticalSection(&s->lock);
    if (count > 0)
        memcpy(s->pending, fw, (size_t)count * sizeof(*fw));
    s->pending_count = count;
    s->forward_table_dirty = 1;
    LeaveCriticalSection(&s->lock);

    SetEvent(s->fwd_evt);
    return 0;
}

/* 功能：发出停止信号并等待会话线程退出，随后释放同步对象和敏感凭据。 */
void pf_ssh_stop(pf_ssh *s)
{
    if (s == NULL)
        return;
    SetEvent(s->stop_evt);
    WaitForSingleObject(s->thread, INFINITE);
    CloseHandle(s->thread);
    CloseHandle(s->stop_evt);
    CloseHandle(s->fwd_evt);
    CloseHandle(s->direct_idle);
    DeleteCriticalSection(&s->lock);
    if (s->password_owned != NULL) {
        SecureZeroMemory(s->password_owned, strlen(s->password_owned));
        free(s->password_owned);
    }
    free(s);
}

/* 功能：线程安全地读取 SSH 状态，并可选复制状态详情到调用方缓冲区。 */
pf_ssh_state pf_ssh_get_state(pf_ssh *s, char *detail, size_t detail_cb)
{
    pf_ssh_state state;

    if (s == NULL)
        return PF_SSH_STOPPED;

    EnterCriticalSection(&s->lock);
    state = s->state;
    if (detail != NULL && detail_cb > 0) {
        size_t n = strlen(s->detail);
        if (n >= detail_cb)
            n = detail_cb - 1;
        memcpy(detail, s->detail, n);
        detail[n] = '\0';
    }
    LeaveCriticalSection(&s->lock);
    return state;
}

/* 功能：线程安全地获取 SSH 会话状态及最近一次认证会话的协商信息快照。 */
void pf_ssh_get_info(pf_ssh *s, pf_ssh_info *out)
{
    if (out == NULL)
        return;
    memset(out, 0, sizeof(*out));
    if (s == NULL) {
        out->state = PF_SSH_STOPPED;
        return;
    }

    EnterCriticalSection(&s->lock);
    out->state = s->state;
    snprintf(out->detail, sizeof(out->detail), "%s", s->detail);
    snprintf(out->hostkey_fp, sizeof(out->hostkey_fp), "%s", s->hostkey_fp);
    snprintf(out->auth, sizeof(out->auth), "%s", s->auth);
    snprintf(out->kex, sizeof(out->kex), "%s", s->kex);
    snprintf(out->cipher, sizeof(out->cipher), "%s", s->cipher);
    if (s->state == PF_SSH_READY && s->connected_at != 0)
        out->connected_ms = GetTickCount64() - s->connected_at;
    LeaveCriticalSection(&s->lock);
}

/* 功能：取消排队和活动中的直连请求，并等待所有完成回调结束；超时返回 -1。 */
int pf_ssh_cancel_direct(pf_ssh *s, unsigned timeout_ms)
{
    DWORD start;

    if (s == NULL)
        return -1;

    EnterCriticalSection(&s->lock);
    if (s->direct_count == 0) {
        s->direct_cancel = 0;
        LeaveCriticalSection(&s->lock);
        return 0;
    }
    s->direct_cancel = 1;
    LeaveCriticalSection(&s->lock);
    SetEvent(s->fwd_evt);

    start = GetTickCount();
    for (;;) {
        unsigned left;

        EnterCriticalSection(&s->lock);
        left = s->direct_count;
        LeaveCriticalSection(&s->lock);
        if (left == 0) {
            InterlockedExchange(&s->direct_cancel, 0);
            return 0;
        }
        if (GetTickCount() - start >= timeout_ms)
            return -1;
        WaitForSingleObject(s->direct_idle, 10);
    }
}

/* 功能：复制会话唤醒事件句柄，调用方负责关闭副本；副本可在会话停止后继续持有。 */
void *pf_ssh_duplicate_wake(pf_ssh *s)
{
    HANDLE duplicate = NULL;
    if (s != NULL)
        DuplicateHandle(GetCurrentProcess(), s->fwd_evt, GetCurrentProcess(),
                        &duplicate, 0, FALSE, DUPLICATE_SAME_ACCESS);
    return duplicate;
}

/* 功能：检查通道所属会话是否处于非阻塞模式，不修改会话阻塞设置。 */
int pf_ssh_channel_prepare(ssh_channel ch)
{
    if (ch == NULL)
        return -1;
    return ssh_is_blocking(ssh_channel_get_session(ch)) ? -1 : 0;
}

/* 功能：向通道发送 EOF（若仍打开），关闭并释放通道。 */
void pf_ssh_channel_free(ssh_channel ch)
{
    if (ch == NULL)
        return;
    if (ssh_channel_is_open(ch))
        ssh_channel_send_eof(ch);
    ssh_channel_close(ch);
    ssh_channel_free(ch);
}
