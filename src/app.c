#include "forward.h"

#include "app.h"
#include "sftp_client.h"
#include "log.h"
#include "util.h"

#include <process.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PF_APP_QUEUE 16

typedef enum {
    APP_CMD_CONNECT = 1,
    APP_CMD_DISCONNECT,
    APP_CMD_TERMINAL_CONNECT,
    APP_CMD_TERMINAL_DISCONNECT,
    APP_CMD_SFTP_CONNECT,
    APP_CMD_SFTP_DISCONNECT,
    APP_CMD_SAVE,
    APP_CMD_RULE_ADD,
    APP_CMD_RULE_UPDATE,
    APP_CMD_RULE_REMOVE,
    APP_CMD_RULE_RESTORE,
    APP_CMD_RULE_ENABLE,
    APP_CMD_RULE_ENABLE_ALL,
    APP_CMD_EXEC,
    APP_CMD_SHELL_START,
    APP_CMD_SHELL_WRITE,
    APP_CMD_SHELL_INTERRUPT,
    APP_CMD_SHELL_RESIZE,
    APP_CMD_SOCKS_SERVER
} app_cmd_kind;

typedef struct {
    app_cmd_kind kind;
    pf_app_credentials creds;
    char *password; /* owned copy handed to creds.password */
    pf_rule rule;   /* RULE_ADD / RULE_RESTORE */
    int index;      /* RULE_REMOVE / RULE_RESTORE / RULE_ENABLE */
    int enabled;    /* RULE_RESTORE / RULE_ENABLE / RULE_ENABLE_ALL */
    unsigned cols;
    unsigned rows;
    char *exec_cmd; /* EXEC, owned copy */
    unsigned generation;
    size_t shell_length;
    char *shell_input;   /* SHELL_WRITE, owned copy */
    pf_socks_options socks; /* SOCKS_SERVER, fixed buffers only */
} app_cmd;

/* 功能：在任意产生日志的线程中仅转换 UTF-8 文本并投递到界面窗口；窗口句柄通过上下文传入，
   pf_app_shutdown() 在日志锁下替换该上下文，投递到已销毁窗口也无害。 */
static void app_log_sink(pf_log_level level, const char *line, void *ctx)
{
    HWND window = (HWND)ctx;
    wchar_t *text;

    if (window == NULL || line == NULL)
        return;

    text = pf_utf8_to_wide_dup(line);
    if (text == NULL)
        return;

    if (!PostMessageW(window, PF_WM_APP_LOG, (WPARAM)level, (LPARAM)text))
        free(text);
}

static pf_config g_config;
static pf_forward_manager *g_manager;
static pf_ssh *g_terminal_ssh;
static pf_app_state g_terminal_state;
static char g_terminal_detail[512];
static int g_terminal_shell_requested;
static int g_terminal_ready;
static LONG g_terminal_generation;
static LONG g_terminal_shell_closed;
static unsigned g_terminal_cols = 80, g_terminal_rows = 24;
#ifdef PF_APP_TEST
static wchar_t g_test_known_hosts[1024];
#endif
static pf_app_state g_state = PF_APP_OFFLINE;
static pf_ssh_state g_ssh_state = PF_SSH_STOPPED;
static pf_ssh_info g_info;
static char g_detail[512];
static int g_legacy_migrated;
static int g_password_lost;
static int g_rule_enabled;
static int g_rule_bound;
static unsigned g_active;
static unsigned long long g_to_remote;
static unsigned long long g_to_local;
static int g_rule_bits[PF_CONFIG_MAX_RULES];
static pf_app_rule g_rows[PF_CONFIG_MAX_RULES];
static unsigned g_rules_seq;

/* Protects the command queue, the snapshot and the password view. The config
   itself is owned by the control thread. */
static CRITICAL_SECTION g_lock;
static CONDITION_VARIABLE g_cv;
static app_cmd g_queue[PF_APP_QUEUE];
static unsigned g_qhead;
static unsigned g_qtail;
static unsigned g_qcount;
static int g_stop;
static HANDLE g_thread;
static pf_app_snapshot g_snap;
static char *g_password_view;
static char *g_socks_password_view;
static char *g_host_password_views[PF_CONFIG_MAX_HOSTS];
static HWND g_ui_window; /* main window for PF_WM_APP_TERM posts */

/* 功能：将一行终端文本转换为宽字符并投递到界面窗口，由界面线程负责释放文本。 */
static void term_post(int kind, const char *utf8)
{
    wchar_t *text;

    if (g_ui_window == NULL || utf8 == NULL)
        return;
    text = pf_utf8_to_wide_dup(utf8);
    if (text == NULL)
        return;
    if (!PostMessageW(g_ui_window, PF_WM_APP_TERM, (WPARAM)(((unsigned)InterlockedCompareExchange(&g_terminal_generation, 0, 0) << 8) | (unsigned)kind), (LPARAM)text))
        free(text);
}

/* 功能：将源字符串安全复制到指定容量的缓冲区，源为空时写入空字符串。 */
static void copy_string(char *dst, size_t dst_cb, const char *src)
{
    if (dst == NULL || dst_cb == 0)
        return;
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, dst_cb, "%s", src);
}

/* 功能：释放命令所拥有的密码、命令文本和 shell 输入，并安全清零命令结构。 */
static void cmd_clear(app_cmd *cmd)
{
    if (cmd->password != NULL) {
        SecureZeroMemory(cmd->password, strlen(cmd->password));
        free(cmd->password);
    }
    free(cmd->exec_cmd);
    free(cmd->shell_input);
    SecureZeroMemory(cmd, sizeof(*cmd));
}

/* 功能：在锁保护下将命令放入有界队列并唤醒控制线程；停止或队列已满时返回失败。 */
static int queue_push(const app_cmd *cmd)
{
    int rc = -1;

    EnterCriticalSection(&g_lock);
    if (g_stop) {
        /* shutting down; the caller still owns the password */
    } else if (g_qcount < PF_APP_QUEUE) {
        g_queue[g_qtail] = *cmd;
        g_qtail = (g_qtail + 1) % PF_APP_QUEUE;
        g_qcount++;
        WakeConditionVariable(&g_cv);
        rc = 0;
    }
    LeaveCriticalSection(&g_lock);
    return rc;
}

/* 功能：更新供界面读取的登录密码副本，并在替换旧副本前清除其内容。 */
static void set_password_view(const char *utf8)
{
    char *copy = NULL;

    if (utf8 != NULL && *utf8 != '\0') {
        copy = pf_utf8_dup(utf8);
        if (copy == NULL)
            return;
    }

    EnterCriticalSection(&g_lock);
    if (g_password_view != NULL) {
        SecureZeroMemory(g_password_view, strlen(g_password_view));
        free(g_password_view);
    }
    g_password_view = copy;
    LeaveCriticalSection(&g_lock);
}

/* 功能：更新供界面读取的 SOCKS5 密码副本，并在替换旧副本前清除其内容。 */
static void set_socks_password_view(const char *utf8)
{
    char *copy = NULL;

    if (utf8 != NULL && *utf8 != '\0') {
        copy = pf_utf8_dup(utf8);
        if (copy == NULL)
            return;
    }

    EnterCriticalSection(&g_lock);
    if (g_socks_password_view != NULL) {
        SecureZeroMemory(g_socks_password_view, strlen(g_socks_password_view));
        free(g_socks_password_view);
    }
    g_socks_password_view = copy;
    LeaveCriticalSection(&g_lock);
}

/* 功能：将当前配置保存到默认 cfg.ini 路径，定位或写入失败时记录警告。 */
static void save_config(void)
{
    wchar_t path[1024];
#ifdef PF_APP_TEST
    if (g_test_known_hosts[0]) return;
#endif

    if (pf_config_default_path(path, 1024) != 0) {
        pf_log_write(PF_LOG_WARN, "无法定位 cfg.ini，配置未保存");
        return;
    }
    if (pf_config_save(&g_config, path) != 0)
        pf_log_write(PF_LOG_WARN, "写入 cfg.ini 失败");
}

/* 功能：用界面提交的连接凭据更新全局配置，并安全替换密码及其界面读取副本。 */
static void config_from_creds(const pf_app_credentials *creds)
{
    copy_string(g_config.host, sizeof(g_config.host), creds->host);
    g_config.port = creds->port != 0 ? creds->port : 22;
    copy_string(g_config.user, sizeof(g_config.user),
                creds->user[0] != '\0' ? creds->user : "root");
    wcscpy(g_config.key_path, creds->key_path);
    g_config.auth_mode = creds->auth_mode;
    g_config.start_minimized = creds->start_minimized;
    g_config.autostart = creds->autostart;
    g_config.auto_reconnect = creds->auto_reconnect;
    g_config.theme = creds->theme;
    wcsncpy(g_config.terminal_font, creds->terminal_font, LF_FACESIZE - 1);
    g_config.terminal_font[LF_FACESIZE - 1] = L'\0';
    if (creds->terminal_font_px >= 12 && creds->terminal_font_px <= 48)
        g_config.terminal_font_px = creds->terminal_font_px;
    g_config.terminal_highlight = creds->terminal_highlight != 0;
    if (creds->terminal_scheme >= 0 && creds->terminal_scheme <= 1)
        g_config.terminal_scheme = creds->terminal_scheme;

    if (g_config.password != NULL) {
        SecureZeroMemory(g_config.password, strlen(g_config.password));
        free(g_config.password);
        g_config.password = NULL;
    }
    if (creds->password != NULL && creds->password[0] != '\0')
        g_config.password = pf_utf8_dup(creds->password);

    set_password_view(g_config.password);
}

/* 功能：将应用状态标记为致命错误、保存错误详情并写入错误日志。 */
static void set_fatal(const char *message)
{
    g_state = PF_APP_FATAL;
    copy_string(g_detail, sizeof(g_detail), message);
    pf_log_write(PF_LOG_ERROR, "%s", message);
}

/* 功能：清空 SSH 会话信息和错误详情，并将应用及 SSH 状态重置为离线。 */
static void clear_session(void)
{
    memset(&g_info, 0, sizeof(g_info));
    g_info.state = PF_SSH_STOPPED;
    g_detail[0] = '\0';
    g_ssh_state = PF_SSH_STOPPED;
    g_state = PF_APP_OFFLINE;
}

/* ---------------------------------------------------------------- */
/* Rule editing helpers (control thread only)                       */
/* ---------------------------------------------------------------- */

typedef struct {
    pf_rule rules[PF_CONFIG_MAX_RULES];
    int bits[PF_CONFIG_MAX_RULES];
    int count;
} rule_backup;

/* 功能：备份当前规则表及对应的运行时启用状态，供修改失败时回滚。 */
static void rules_backup_save(rule_backup *backup)
{
    backup->count = g_config.rule_count;
    memcpy(backup->rules, g_config.rules,
           (size_t)backup->count * sizeof(pf_rule));
    memcpy(backup->bits, g_rule_bits,
           (size_t)backup->count * sizeof(int));
}

/* 功能：从备份恢复配置中的规则表及其运行时启用状态。 */
static void rules_backup_restore(const rule_backup *backup)
{
    g_config.rule_count = backup->count;
    memcpy(g_config.rules, backup->rules,
           (size_t)backup->count * sizeof(pf_rule));
    memcpy(g_rule_bits, backup->bits, (size_t)backup->count * sizeof(int));
}

/* 功能：将持久化规则和运行时启用开关应用到当前转发会话；会话离线时不执行操作并返回 0。 */
static int apply_runtime_rules(void)
{
    pf_forward_rule rows[PF_CONFIG_MAX_RULES];
    unsigned count = (unsigned)g_config.rule_count;

    if (g_manager == NULL)
        return 0;
    for (unsigned i = 0; i < count; i++) {
        rows[i].rule = g_config.rules[i];
        rows[i].enabled = g_rule_bits[i] != 0;
    }
    return pf_forward_apply_rules(g_manager, rows, count, "0.0.0.0",
                                  g_config.socks_bind);
}

/* 功能：统计除指定索引外当前配置中的 SOCKS5 规则数量。 */
static int count_socks_rules(int skip_index)
{
    int count = 0;

    for (int i = 0; i < g_config.rule_count; i++) {
        if (i != skip_index && g_config.rules[i].kind == PF_RULE_SOCKS)
            count++;
    }
    return count;
}

/* 功能：校验新增或更新的规则，返回中文拒绝原因；可选检查规则表容量。 */
static const char *rule_reject_reason(const pf_rule *rule, int skip_index,
                                      int check_capacity)
{
    if (rule == NULL)
        return "规则无效";
    if (rule->kind != PF_RULE_FORWARD && rule->kind != PF_RULE_SOCKS &&
        rule->kind != PF_RULE_LOCAL)
        return "规则类型无效";
    if (rule->local_port == 0)
        return "本地端口需为 1–65535 的整数";
    if (rule->kind == PF_RULE_FORWARD) {
        if (rule->remote_port == 0)
            return "远程端口需为 1–65535 的整数";
        for (int i = 0; i < g_config.rule_count; i++) {
            if (i == skip_index ||
                g_config.rules[i].kind != PF_RULE_FORWARD)
                continue;
            if (g_config.rules[i].remote_port == rule->remote_port)
                return "该远程端口已有转发规则";
        }
    } else if (rule->kind == PF_RULE_LOCAL) {
        if (rule->target_host[0] == '\0')
            return "目标主机不能为空";
        if (rule->remote_port == 0)
            return "目标端口需为 1–65535 的整数";
        for (int i = 0; i < g_config.rule_count; i++) {
            if (i == skip_index)
                continue;
            if (g_config.rules[i].kind != PF_RULE_LOCAL &&
                g_config.rules[i].kind != PF_RULE_SOCKS)
                continue;
            if (g_config.rules[i].local_port == rule->local_port)
                return "该本机端口已有监听规则";
        }
    } else if (count_socks_rules(skip_index) >= 1) {
        return "只能创建一条 SOCKS5 规则";
    }
    if (rule->kind == PF_RULE_SOCKS) {
        for (int i = 0; i < g_config.rule_count; i++) {
            if (i != skip_index && g_config.rules[i].kind == PF_RULE_LOCAL &&
                g_config.rules[i].local_port == rule->local_port)
                return "该本机端口已有监听规则";
        }
    }
    if (check_capacity && g_config.rule_count >= PF_CONFIG_MAX_RULES)
        return "最多支持 64 条规则";
    return NULL;
}

/* 功能：校验并新增转发规则后应用到活动会话，失败时回滚，成功时保存配置。 */
static void handle_rule_add(const app_cmd *cmd)
{
    rule_backup backup;
    pf_rule rule = cmd->rule;
    const char *reason = rule_reject_reason(&rule, -1, 1);

    if (reason != NULL) {
        pf_log_write(PF_LOG_ERROR, "规则创建被拒绝：%s", reason);
        g_rules_seq++;
        return;
    }

    rules_backup_save(&backup);
    if (pf_config_add_rule_ex(&g_config, rule.kind, rule.remote_port,
                              rule.local_port, rule.target_host) != 0) {
        pf_log_write(PF_LOG_ERROR, "规则创建失败：规则表已满");
        g_rules_seq++;
        return;
    }
    g_rule_bits[g_config.rule_count - 1] = 1;

    if (apply_runtime_rules() != 0) {
        rules_backup_restore(&backup);
        apply_runtime_rules();
        pf_log_write(PF_LOG_ERROR, "规则应用失败，已回滚到修改前的规则");
        g_rules_seq++;
        return;
    }

    save_config();
    g_rules_seq++;
    if (rule.kind == PF_RULE_SOCKS)
        pf_log_write(PF_LOG_INFO, "已创建 SOCKS5 规则：127.0.0.1:%u",
                     (unsigned)rule.local_port);
    else if (rule.kind == PF_RULE_LOCAL)
        pf_log_write(PF_LOG_INFO, "已创建本地转发规则：127.0.0.1:%u → %s:%u",
                     (unsigned)rule.local_port, rule.target_host,
                     (unsigned)rule.remote_port);
    else
        pf_log_write(PF_LOG_INFO, "已创建转发规则：远程 %u → 本地 %u",
                     (unsigned)rule.remote_port, (unsigned)rule.local_port);
}

/* 功能：校验并就地更新指定规则，应用失败时恢复原规则并记录结果。 */
static void handle_rule_update(const app_cmd *cmd)
{
    rule_backup backup;
    pf_rule rule = cmd->rule;
    int index = cmd->index;
    const char *reason;

    if (index < 0 || index >= g_config.rule_count) {
        pf_log_write(PF_LOG_ERROR, "更新规则失败：规则不存在");
        g_rules_seq++;
        return;
    }
    if (rule.kind != g_config.rules[index].kind) {
        pf_log_write(PF_LOG_ERROR, "更新规则失败：不能更改转发方向");
        g_rules_seq++;
        return;
    }
    /* The table stays the same size, so the capacity check does not apply. */
    reason = rule_reject_reason(&rule, index, 0);
    if (reason != NULL) {
        pf_log_write(PF_LOG_ERROR, "规则更新被拒绝：%s", reason);
        g_rules_seq++;
        return;
    }

    rules_backup_save(&backup);
    if (pf_config_set_rule(&g_config, index, rule.kind, rule.remote_port,
                           rule.local_port, rule.target_host) != 0) {
        pf_log_write(PF_LOG_ERROR, "更新规则失败：规则无效");
        g_rules_seq++;
        return;
    }

    if (apply_runtime_rules() != 0) {
        rules_backup_restore(&backup);
        apply_runtime_rules();
        pf_log_write(PF_LOG_ERROR, "规则应用失败，更新已回滚");
        g_rules_seq++;
        return;
    }

    save_config();
    g_rules_seq++;
    if (rule.kind == PF_RULE_SOCKS)
        pf_log_write(PF_LOG_INFO, "已更新 SOCKS5 规则：127.0.0.1:%u",
                     (unsigned)rule.local_port);
    else if (rule.kind == PF_RULE_LOCAL)
        pf_log_write(PF_LOG_INFO, "已更新本地转发规则：127.0.0.1:%u → %s:%u",
                     (unsigned)rule.local_port, rule.target_host,
                     (unsigned)rule.remote_port);
    else
        pf_log_write(PF_LOG_INFO, "已更新转发规则：远程 %u → 本地 %u",
                     (unsigned)rule.remote_port, (unsigned)rule.local_port);
}

/* 功能：删除指定规则及其运行状态，应用失败时恢复备份，成功后保存配置。 */
static void handle_rule_remove(const app_cmd *cmd)
{
    rule_backup backup;
    int index = cmd->index;
    pf_rule removed;

    if (index < 0 || index >= g_config.rule_count) {
        pf_log_write(PF_LOG_ERROR, "删除规则失败：规则不存在");
        g_rules_seq++;
        return;
    }
    removed = g_config.rules[index];
    rules_backup_save(&backup);

    if (pf_config_remove_rule(&g_config, index) != 0) {
        pf_log_write(PF_LOG_ERROR, "删除规则失败：索引无效");
        g_rules_seq++;
        return;
    }
    memmove(&g_rule_bits[index], &g_rule_bits[index + 1],
            (size_t)(g_config.rule_count - index) * sizeof(int));

    if (apply_runtime_rules() != 0) {
        rules_backup_restore(&backup);
        apply_runtime_rules();
        pf_log_write(PF_LOG_ERROR, "规则应用失败，删除已回滚");
        g_rules_seq++;
        return;
    }

    save_config();
    g_rules_seq++;
    if (removed.kind == PF_RULE_SOCKS)
        pf_log_write(PF_LOG_INFO, "已删除 SOCKS5 规则：127.0.0.1:%u",
                     (unsigned)removed.local_port);
    else if (removed.kind == PF_RULE_LOCAL)
        pf_log_write(PF_LOG_INFO, "已删除本地转发规则：127.0.0.1:%u → %s:%u",
                     (unsigned)removed.local_port, removed.target_host,
                     (unsigned)removed.remote_port);
    else
        pf_log_write(PF_LOG_INFO, "已删除转发规则：远程 %u → 本地 %u",
                     (unsigned)removed.remote_port,
                     (unsigned)removed.local_port);
}

/* 功能：在指定位置恢复已删除的规则和启用状态，运行时应用失败时回滚。 */
static void handle_rule_restore(const app_cmd *cmd)
{
    rule_backup backup;
    pf_rule rule = cmd->rule;
    int index = cmd->index;
    const char *reason;

    if (index < 0 || index > g_config.rule_count) {
        pf_log_write(PF_LOG_ERROR, "撤销删除失败：插入位置无效");
        g_rules_seq++;
        return;
    }
    reason = rule_reject_reason(&rule, -1, 1);
    if (reason != NULL) {
        pf_log_write(PF_LOG_ERROR, "撤销删除失败：%s", reason);
        g_rules_seq++;
        return;
    }

    rules_backup_save(&backup);
    if (index < g_config.rule_count) {
        memmove(&g_config.rules[index + 1], &g_config.rules[index],
                (size_t)(g_config.rule_count - index) * sizeof(pf_rule));
        memmove(&g_rule_bits[index + 1], &g_rule_bits[index],
                (size_t)(g_config.rule_count - index) * sizeof(int));
    }
    g_config.rules[index] = rule;
    g_rule_bits[index] = cmd->enabled ? 1 : 0;
    g_config.rule_count++;

    if (apply_runtime_rules() != 0) {
        rules_backup_restore(&backup);
        apply_runtime_rules();
        pf_log_write(PF_LOG_ERROR, "规则应用失败，撤销已回滚");
        g_rules_seq++;
        return;
    }

    save_config();
    g_rules_seq++;
    pf_log_write(PF_LOG_INFO, "已恢复被删除的规则");
}

/* 功能：启用或停用指定规则；无会话或规则无效时记录提示，运行时失败则恢复原状态。 */
static void handle_rule_enable(const app_cmd *cmd)
{
    int index = cmd->index;
    int enabled = cmd->enabled ? 1 : 0;

    if (g_manager == NULL) {
        pf_log_write(PF_LOG_WARN, "请先建立 SSH 会话再启停规则");
        g_rules_seq++;
        return;
    }
    if (index < 0 || index >= g_config.rule_count) {
        pf_log_write(PF_LOG_ERROR, "启停规则失败：规则不存在");
        g_rules_seq++;
        return;
    }
    if (g_rule_bits[index] == enabled) {
        g_rules_seq++;
        return;
    }

    g_rule_bits[index] = enabled;
    if (pf_forward_set_enabled(g_manager, (unsigned)index, enabled) != 0) {
        g_rule_bits[index] = !enabled;
        pf_forward_set_enabled(g_manager, (unsigned)index, !enabled);
        pf_log_write(PF_LOG_ERROR, "规则%s失败：会话当前不可用",
                     enabled ? "启动" : "停止");
    } else {
        pf_log_write(PF_LOG_INFO, "规则已%s（索引 %d）",
                     enabled ? "启动" : "停止", index);
    }
    g_rules_seq++;
}

/* 功能：批量设置所有规则的运行时启用状态，并在应用失败时恢复备份。 */
static void handle_rule_enable_all(const app_cmd *cmd)
{
    rule_backup backup;
    int enabled = cmd->enabled ? 1 : 0;

    if (g_manager == NULL) {
        pf_log_write(PF_LOG_WARN, "请先建立 SSH 会话再批量启停规则");
        g_rules_seq++;
        return;
    }

    rules_backup_save(&backup);
    for (int i = 0; i < g_config.rule_count; i++)
        g_rule_bits[i] = enabled;
    if (apply_runtime_rules() != 0) {
        rules_backup_restore(&backup);
        apply_runtime_rules();
        pf_log_write(PF_LOG_ERROR, "批量%s失败：会话当前不可用",
                     enabled ? "启动" : "停止");
    } else {
        pf_log_write(PF_LOG_INFO, "已%s全部规则（%d 条）",
                     enabled ? "启动" : "停止", g_config.rule_count);
    }
    g_rules_seq++;
}

/* 功能：保存并校验连接凭据，启动 SSH 转发会话，并在新会话中启用全部持久化规则。 */
static void handle_connect(const app_cmd *cmd)
{
    pf_ssh_options options;
    pf_forward_manager *manager = NULL;

    if (g_manager != NULL) {
        pf_log_write(PF_LOG_WARN, "已有会话，忽略重复的连接请求");
        return;
    }

    config_from_creds(&cmd->creds);
    pf_config_record_host(&g_config, g_config.host, g_config.port,
                          g_config.auth_mode, g_config.key_path,
                          g_config.password);
    save_config();

    if (g_config.host[0] == '\0') {
        set_fatal("服务器地址为空，请输入主机名或 IP");
        return;
    }
    if (g_config.auth_mode == PF_AUTH_PASSWORD) {
        if (g_config.password == NULL || g_config.password[0] == '\0') {
            set_fatal("未输入登录密码");
            return;
        }
    } else if (g_config.key_path[0] == L'\0') {
        set_fatal("未选择私钥文件");
        return;
    }

    memset(&options, 0, sizeof(options));
    copy_string(options.host, sizeof(options.host), g_config.host);
    options.port = g_config.port;
    copy_string(options.user, sizeof(options.user), g_config.user);
    options.password =
        (g_config.auth_mode == PF_AUTH_PASSWORD) ? g_config.password : NULL;
    wcscpy(options.key_path, g_config.key_path);
#ifdef PF_APP_TEST
    wcscpy(options.known_hosts, g_test_known_hosts);
#endif

    /* A fresh session starts with every persisted rule enabled. */
    for (int i = 0; i < g_config.rule_count; i++)
        g_rule_bits[i] = 1;

    if (pf_forward_start(&manager, &options, g_config.rules,
                         (unsigned)g_config.rule_count, "0.0.0.0",
                         g_config.socks_bind) != 0) {
        set_fatal("无法启动转发会话（规则或本地 SOCKS 端口可能已被占用）");
        return;
    }

    g_manager = manager;
    pf_socks_server_set_forward(manager);
    g_state = PF_APP_CONNECTING;
    g_detail[0] = '\0';
    pf_log_write(PF_LOG_INFO, "SSH 会话启动：%s:%u，认证方式=%s，规则 %d 条",
                 g_config.host, (unsigned)g_config.port,
                 g_config.auth_mode == PF_AUTH_PASSWORD ? "密码" : "私钥",
                 g_config.rule_count);
}

/* 功能：停止 SSH 转发会话并清空状态，停止前切断 SOCKS5 服务对该会话的引用。 */
static void handle_disconnect(void)
{
    if (g_manager == NULL) {
        clear_session();
        return;
    }

    g_state = PF_APP_STOPPING;
    pf_log_write(PF_LOG_INFO, "正在断开 SSH 会话…");
    /* New SOCKS5 exits must fail rather than hand sockets to a dying session. */
    pf_socks_server_set_forward(NULL);
    pf_forward_stop(g_manager);
    g_manager = NULL;
    clear_session();
    pf_log_write(PF_LOG_INFO, "SSH 会话已断开");
}

/* 功能：在会话线程中将捕获的标准输出拆为终端行并投递；标准输出不写会话日志，日志仅记录命令及退出状态。 */
static void exec_output_cb(int exit_status, const char *output, void *opaque)
{
    char line[400];
    size_t used = 0;
    const char *p = output;

    (void)opaque;
    if (exit_status < 0) {
        pf_log_write(PF_LOG_WARN, "远程命令执行失败：会话中断或通道错误");
        term_post(PF_TERM_STATUS, "远程命令执行失败：会话中断或通道错误");
        return;
    }

    while (p != NULL && *p != '\0') {
        char c = *p++;

        if (c == '\r')
            continue;
        if (c == '\n' || used == sizeof(line) - 1) {
            line[used] = '\0';
            if (used > 0)
                term_post(PF_TERM_OUT, line);
            used = 0;
            if (c == '\n')
                continue;
        }
        line[used++] = c;
    }
    if (used > 0) {
        line[used] = '\0';
        term_post(PF_TERM_OUT, line);
    }
    pf_log_write(PF_LOG_INFO, "命令完成，退出码 %d", exit_status);
}

/* 功能：向独立终端 SSH 会话提交远程命令，并向界面回显命令或提交失败原因。 */
static void handle_exec(const app_cmd *cmd)
{
    if (cmd->exec_cmd == NULL)
        return;
    term_post(PF_TERM_CMD, cmd->exec_cmd);
    if (g_terminal_ssh == NULL) {
        pf_log_write(PF_LOG_WARN, "尚未连接，命令未执行");
        term_post(PF_TERM_STATUS, "尚未连接，命令未执行");
        return;
    }

    if (pf_ssh_exec(g_terminal_ssh, cmd->exec_cmd, exec_output_cb, NULL) != 0) {
        pf_log_write(PF_LOG_WARN, "命令未被接受：会话尚未就绪或请求过多");
        term_post(PF_TERM_STATUS, "命令未被接受：会话尚未就绪或请求过多");
    }
}

/* 功能：将终端原始字节封装为带会话代次的数据包并投递到界面，投递失败时释放数据包。 */
static void term_post_raw(const char *bytes, size_t length)
{
    pf_term_packet *packet;
    size_t allocation;
    if (g_ui_window == NULL || bytes == NULL || length == 0 ||
        length > 65536 || length > SIZE_MAX - sizeof(*packet))
        return;
    allocation = sizeof(*packet) + length;
    packet = malloc(allocation);
    if (packet == NULL)
        return;
    packet->length = length;
    packet->generation = (unsigned)InterlockedCompareExchange(&g_terminal_generation, 0, 0);
    memcpy(packet->bytes, bytes, length);
    if (!PostMessageW(g_ui_window, PF_WM_APP_TERM_RAW, 0, (LPARAM)packet))
        free(packet);
}

/* 功能：接收 SSH shell 输出回调并将原始字节转发给终端界面。 */
static void shell_output_cb(const char *output, size_t length, void *opaque)
{
    (void)opaque;
    term_post_raw(output, length);
}

/* 功能：接收 SSH shell 状态变化，向终端界面发布状态详情并标记 shell 已关闭。 */
static void shell_state_cb(const char *detail, void *opaque)
{
    (void)opaque;
    term_post(PF_TERM_STATUS, detail);
    InterlockedExchange(&g_terminal_shell_closed, 1);
}

/* 功能：停止独立终端 SSH 会话并等待回调结束，然后递增会话代次并重置终端状态；调用在控制线程执行。 */
static void handle_terminal_disconnect(void)
{
    if (g_terminal_ssh != NULL) {
        pf_ssh_stop(g_terminal_ssh);
        g_terminal_ssh = NULL;
    }
    InterlockedIncrement(&g_terminal_generation);
    g_terminal_state = PF_APP_OFFLINE;
    g_terminal_ready = 0;
    g_terminal_shell_requested = 0;
    InterlockedExchange(&g_terminal_shell_closed, 0);
    copy_string(g_terminal_detail, sizeof(g_terminal_detail), "终端已断开");
}

/* 功能：校验终端连接凭据并启动独立的 SSH 会话，初始化 shell 状态供控制线程轮询。 */
static void handle_terminal_connect(const app_cmd *cmd)
{
    const pf_app_credentials *c = &cmd->creds;
    pf_ssh_options options = {0};
    if (g_terminal_ssh != NULL) return;
    InterlockedIncrement(&g_terminal_generation);
    g_terminal_state = PF_APP_FATAL;
    if (!c->host[0]) {
        copy_string(g_terminal_detail, sizeof(g_terminal_detail), "请输入终端服务器地址");
        return;
    }
    if ((c->auth_mode == PF_AUTH_PASSWORD && (!c->password || !c->password[0])) ||
        (c->auth_mode == PF_AUTH_KEY && !c->key_path[0])) {
        copy_string(g_terminal_detail, sizeof(g_terminal_detail), "终端登录密码或私钥为空");
        return;
    }
    pf_config_record_host(&g_config, c->host, c->port ? c->port : 22,
                          c->auth_mode, c->key_path, c->password);
    save_config();
    copy_string(options.host, sizeof(options.host), c->host);
    options.port = c->port ? c->port : 22;
    copy_string(options.user, sizeof(options.user), c->user[0] ? c->user : "root");
    options.password = c->auth_mode == PF_AUTH_PASSWORD ? c->password : NULL;
    wcscpy(options.key_path, c->key_path);
#ifdef PF_APP_TEST
    wcscpy(options.known_hosts, g_test_known_hosts);
#endif
    if (pf_ssh_start(&g_terminal_ssh, &options, NULL, NULL) != 0) {
        copy_string(g_terminal_detail, sizeof(g_terminal_detail), "无法启动独立终端 SSH 会话");
        return;
    }
    g_terminal_state = PF_APP_CONNECTING;
    g_terminal_shell_requested = 0;
    g_terminal_ready = 0;
    InterlockedExchange(&g_terminal_shell_closed, 0);
    copy_string(g_terminal_detail, sizeof(g_terminal_detail), "终端 SSH 连接中…");
}

/* 功能：轮询独立终端 SSH 和 shell 状态，按需启动 shell 并更新终端连接详情。 */
static void sample_terminal(void)
{
    pf_ssh_state state;
    if (g_terminal_ssh == NULL) return;
    state = pf_ssh_get_state(g_terminal_ssh, g_terminal_detail, sizeof(g_terminal_detail));
    g_terminal_ready = 0;
    switch (state) {
    case PF_SSH_READY:
        g_terminal_state = PF_APP_ONLINE;
        if (!g_terminal_shell_requested) {
            pf_ssh_shell_resize(g_terminal_ssh, g_terminal_cols, g_terminal_rows);
            if (pf_ssh_shell_start(g_terminal_ssh, shell_output_cb, NULL, shell_state_cb) == 0)
                g_terminal_shell_requested = 1;
        }
        g_terminal_ready = pf_ssh_shell_is_started(g_terminal_ssh);
        if (InterlockedCompareExchange(&g_terminal_shell_closed, 0, 0)) {
            handle_terminal_disconnect();
            g_terminal_state = PF_APP_FATAL;
            copy_string(g_terminal_detail, sizeof(g_terminal_detail), "远端 shell 已结束，请重新连接终端");
        } else if (!g_terminal_ready) {
            copy_string(g_terminal_detail, sizeof(g_terminal_detail), "终端 shell 启动中…");
        }
        break;
    case PF_SSH_FATAL: g_terminal_state = PF_APP_FATAL; break;
    case PF_SSH_RETRYING:
        g_terminal_state = PF_APP_RETRYING;
        g_terminal_shell_requested = 0;
        InterlockedExchange(&g_terminal_shell_closed, 0);
        break;
    case PF_SSH_STOPPED: g_terminal_state = PF_APP_OFFLINE; break;
    default: g_terminal_state = PF_APP_CONNECTING; break;
    }
}

/* 功能：校验并保存 SOCKS5 服务配置，依据启用设置启动或停止监听服务。 */
static void handle_socks_server(const app_cmd *cmd)
{
    pf_socks_options options = cmd->socks;
    pf_socks_status status;

    if (options.port == 0) {
        pf_log_write(PF_LOG_WARN, "SOCKS5 服务端口无效，设置未应用");
        return;
    }
    if (options.exit_mode != 0 && options.exit_mode != 1)
        options.exit_mode = 0;
    if (options.auth_mode != 0 && options.auth_mode != 1)
        options.auth_mode = 0;
    if (options.bind[0] == '\0')
        copy_string(options.bind, sizeof(options.bind), "127.0.0.1");
    if (options.auth_mode != 0 && options.username[0] == '\0') {
        pf_log_write(PF_LOG_WARN, "SOCKS5 服务启用了认证但用户名为空，设置未应用");
        return;
    }
    for (char *p = options.allow; *p != '\0'; p++) {
        if (*p == '\r' || *p == '\n' || *p == '\t')
            *p = ' ';
    }

    g_config.socks_server_enabled = options.enabled ? 1 : 0;
    copy_string(g_config.socks_server_bind, sizeof(g_config.socks_server_bind),
                options.bind);
    g_config.socks_server_port = options.port;
    g_config.socks_server_exit = options.exit_mode;
    g_config.socks_server_auth = options.auth_mode;
    copy_string(g_config.socks_server_user, sizeof(g_config.socks_server_user),
                options.username);
    copy_string(g_config.socks_server_allow, sizeof(g_config.socks_server_allow),
                options.allow);
    if (g_config.socks_server_password != NULL) {
        SecureZeroMemory(g_config.socks_server_password,
                         strlen(g_config.socks_server_password));
        free(g_config.socks_server_password);
        g_config.socks_server_password = NULL;
    }
    if (options.password[0] != '\0')
        g_config.socks_server_password = pf_utf8_dup(options.password);
    set_socks_password_view(g_config.socks_server_password);
    save_config();

    if (!options.enabled) {
        pf_socks_server_stop();
        pf_log_write(PF_LOG_INFO, "SOCKS5 服务已停用");
        return;
    }
    if (pf_socks_server_start(&options, g_manager) != 0) {
        pf_socks_server_get_status(&status);
        pf_log_write(PF_LOG_ERROR, "SOCKS5 服务启动失败：%s", status.detail);
    }
}

/* 功能：在控制线程中按命令类型执行连接、规则、终端、SFTP、配置或 SOCKS5 操作，并释放命令资源。 */
static void handle_command(app_cmd *cmd)
{
    switch (cmd->kind) {
    case APP_CMD_CONNECT:
        handle_connect(cmd);
        break;
    case APP_CMD_DISCONNECT:
        handle_disconnect();
        break;
    case APP_CMD_TERMINAL_CONNECT:
        handle_terminal_connect(cmd);
        break;
    case APP_CMD_TERMINAL_DISCONNECT:
        handle_terminal_disconnect();
        break;
    case APP_CMD_SFTP_CONNECT: {
        pf_ssh_options o = {0};
        const pf_app_credentials *c = &cmd->creds;
        pf_sftp_disconnect();
        if (c->host[0] != '\0') {
            pf_config_record_host(&g_config, c->host,
                                  c->port ? c->port : 22, c->auth_mode,
                                  c->key_path, c->password);
            save_config();
        }
        copy_string(o.host, sizeof(o.host), c->host);
        o.port = c->port ? c->port : 22;
        copy_string(o.user, sizeof(o.user), c->user[0] ? c->user : "root");
        o.password = c->auth_mode == PF_AUTH_PASSWORD ? c->password : NULL;
        wcscpy(o.key_path, c->key_path);
#ifdef PF_APP_TEST
        wcscpy(o.known_hosts, g_test_known_hosts);
#endif
        pf_sftp_connect(&o);
        break;
    }
    case APP_CMD_SFTP_DISCONNECT:
        pf_sftp_disconnect();
        break;
    case APP_CMD_SAVE:
        config_from_creds(&cmd->creds);
        pf_config_record_host(&g_config, g_config.host, g_config.port,
                              g_config.auth_mode, g_config.key_path,
                              g_config.password);
        save_config();
        break;
    case APP_CMD_RULE_ADD:
        handle_rule_add(cmd);
        break;
    case APP_CMD_RULE_UPDATE:
        handle_rule_update(cmd);
        break;
    case APP_CMD_RULE_REMOVE:
        handle_rule_remove(cmd);
        break;
    case APP_CMD_RULE_RESTORE:
        handle_rule_restore(cmd);
        break;
    case APP_CMD_RULE_ENABLE:
        handle_rule_enable(cmd);
        break;
    case APP_CMD_RULE_ENABLE_ALL:
        handle_rule_enable_all(cmd);
        break;
    case APP_CMD_EXEC:
        handle_exec(cmd);
        break;
    case APP_CMD_SHELL_START:
        break; /* independent terminal opens its shell after authentication */
    case APP_CMD_SHELL_WRITE:
        if (cmd->generation != (unsigned)g_terminal_generation) break;
        if (g_terminal_ssh == NULL || !g_terminal_ready ||
            pf_ssh_shell_write(g_terminal_ssh, cmd->shell_input, cmd->shell_length) != 0)
            term_post(PF_TERM_STATUS, "SSH shell 输入未发送");
        break;
    case APP_CMD_SHELL_INTERRUPT:
        if (g_terminal_ssh != NULL && cmd->generation == (unsigned)g_terminal_generation)
            pf_ssh_shell_interrupt(g_terminal_ssh);
        break;
    case APP_CMD_SHELL_RESIZE:
        g_terminal_cols = cmd->cols;
        g_terminal_rows = cmd->rows;
        if (g_terminal_ssh != NULL)
            pf_ssh_shell_resize(g_terminal_ssh, cmd->cols, cmd->rows);
        break;
    case APP_CMD_SOCKS_SERVER:
        handle_socks_server(cmd);
        break;
    }
    cmd_clear(cmd);
}

/* 功能：在控制线程刷新会话状态、规则启用和绑定情况，以及活动连接数与流量计数。 */
static void sample_session(void)
{
    int enabled = 0;
    int bound = 0;
    unsigned active = 0;
    unsigned long long to_remote = 0;
    unsigned long long to_local = 0;
    char detail[512] = "";

    memset(g_rows, 0, sizeof(g_rows));
    for (int i = 0; i < g_config.rule_count; i++) {
        g_rows[i].rule = g_config.rules[i];
        g_rows[i].enabled = g_rule_bits[i] != 0;
    }

    if (g_manager == NULL) {
        g_rule_enabled = 0;
        g_rule_bound = 0;
        g_active = 0;
        g_to_remote = 0;
        g_to_local = 0;
        return;
    }

    g_ssh_state = pf_forward_state(g_manager, detail, sizeof(detail));
    pf_forward_get_info(g_manager, &g_info);
    copy_string(g_detail, sizeof(g_detail), detail);

    if (g_state != PF_APP_STOPPING) {
        switch (g_ssh_state) {
        case PF_SSH_READY:
            g_state = PF_APP_ONLINE;
            break;
        case PF_SSH_RETRYING:
            g_state = PF_APP_RETRYING;
            break;
        case PF_SSH_FATAL:
            g_state = PF_APP_FATAL;
            break;
        case PF_SSH_STOPPED:
            g_state = PF_APP_OFFLINE;
            break;
        default:
            g_state = PF_APP_CONNECTING;
            break;
        }
    }

    for (int i = 0; i < g_config.rule_count; i++) {
        pf_forward_rule_status status;
        pf_app_rule *row = &g_rows[i];

        if (pf_forward_get_rule(g_manager, (unsigned)i, &status) != 0)
            continue;
        row->enabled = status.enabled;
        row->bound_port = status.bound_port;
        row->active = status.active;
        row->total = status.total;
        row->to_remote = status.to_remote;
        row->to_local = status.to_local;
        if (status.enabled)
            enabled++;
        if (status.bound_port != 0)
            bound++;
        active += status.active;
        to_remote += status.to_remote;
        to_local += status.to_local;
    }

    g_rule_enabled = enabled;
    g_rule_bound = bound;
    g_active = active;
    g_to_remote = to_remote;
    g_to_local = to_local;
}

/* 功能：在控制线程汇总应用、会话、规则、SOCKS5 和配置状态，并加锁发布完整一致的界面快照。 */
static void publish_snapshot(void)
{
    pf_app_snapshot snap;

    memset(&snap, 0, sizeof(snap));
    snap.terminal_state = g_terminal_state;
    snap.terminal_ready = g_terminal_ready;
    snap.terminal_generation = (unsigned)g_terminal_generation;
    copy_string(snap.terminal_detail, sizeof(snap.terminal_detail), g_terminal_detail);
    snap.state = g_state;
    snap.ssh_state = (int)g_ssh_state;
    copy_string(snap.detail, sizeof(snap.detail), g_detail);
    copy_string(snap.hostkey_fp, sizeof(snap.hostkey_fp), g_info.hostkey_fp);
    copy_string(snap.auth, sizeof(snap.auth), g_info.auth);
    copy_string(snap.kex, sizeof(snap.kex), g_info.kex);
    copy_string(snap.cipher, sizeof(snap.cipher), g_info.cipher);
    copy_string(snap.mac, sizeof(snap.mac), g_info.mac);
    snap.connected_ms = g_info.connected_ms;
    snap.rule_total = g_config.rule_count;
    snap.rule_enabled = g_rule_enabled;
    snap.rule_bound = g_rule_bound;
    snap.active = g_active;
    snap.to_remote = g_to_remote;
    snap.to_local = g_to_local;
    memcpy(snap.rules, g_rows, sizeof(snap.rules));
    snap.rules_seq = g_rules_seq;
    snap.socks_bind_nonloopback =
        g_config.socks_bind[0] != '\0' &&
        strcmp(g_config.socks_bind, "127.0.0.1") != 0 &&
        strcmp(g_config.socks_bind, "localhost") != 0;

    {
        pf_socks_status ss;

        pf_socks_server_get_status(&ss);
        /* SSH exits are owned by the session; merge its live counters. Safe
           here because this runs on the control thread, which owns g_manager. */
        if (ss.listening && ss.exit_mode == 0 && g_manager != NULL) {
            unsigned active = 0;
            unsigned long long to_target = 0;
            unsigned long long to_client = 0;

            if (pf_forward_socks_stats(g_manager, &active, &to_target,
                                       &to_client) == 0) {
                ss.active = active;
                ss.to_target = to_target;
                ss.to_client = to_client;
            }
        }
        snap.socks_server_enabled = g_config.socks_server_enabled;
        snap.socks_server_listening = ss.listening;
        snap.socks_server_exit = g_config.socks_server_exit;
        snap.socks_server_auth = g_config.socks_server_auth;
        copy_string(snap.socks_server_bind, sizeof(snap.socks_server_bind),
                    g_config.socks_server_bind);
        snap.socks_server_port = g_config.socks_server_port;
        copy_string(snap.socks_server_user, sizeof(snap.socks_server_user),
                    g_config.socks_server_user);
        copy_string(snap.socks_server_allow, sizeof(snap.socks_server_allow),
                    g_config.socks_server_allow);
        snap.socks_server_has_password =
            g_config.socks_server_password != NULL &&
            g_config.socks_server_password[0] != '\0';
        snap.socks_server_active = ss.active;
        snap.socks_server_total = ss.total;
        snap.socks_server_rejected = ss.rejected;
        snap.socks_server_to_target = ss.to_target;
        snap.socks_server_to_client = ss.to_client;
        copy_string(snap.socks_server_detail,
                    sizeof(snap.socks_server_detail), ss.detail);
    }
    copy_string(snap.host, sizeof(snap.host), g_config.host);
    snap.port = g_config.port;
    copy_string(snap.user, sizeof(snap.user), g_config.user);
    snap.host_history_count = g_config.host_history_count;
    for (int i = 0; i < g_config.host_history_count &&
                    i < PF_CONFIG_MAX_HOSTS; i++) {
        const pf_host_record *src = &g_config.host_history[i];
        pf_app_host *dst = &snap.host_history[i];

        copy_string(dst->host, sizeof(dst->host), src->host);
        dst->port = src->port != 0 ? src->port : 22;
        dst->auth_mode = src->auth_mode;
        wcsncpy(dst->key_path, src->key_path,
                sizeof(dst->key_path) / sizeof(dst->key_path[0]) - 1);
        dst->has_password = src->password != NULL && src->password[0] != '\0';
    }
    wcscpy(snap.key_path, g_config.key_path);
    snap.auth_mode = g_config.auth_mode;
    snap.start_minimized = g_config.start_minimized;
    snap.autostart = g_config.autostart;
    snap.auto_reconnect = g_config.auto_reconnect;
    snap.theme = g_config.theme;
    wcsncpy(snap.terminal_font, g_config.terminal_font, LF_FACESIZE - 1);
    snap.terminal_font[LF_FACESIZE - 1] = L'\0';
    snap.terminal_font_px = g_config.terminal_font_px;
    snap.terminal_highlight = g_config.terminal_highlight;
    snap.terminal_scheme = g_config.terminal_scheme;
    snap.legacy_migrated = g_legacy_migrated;
    snap.password_lost = g_password_lost;

    EnterCriticalSection(&g_lock);
    for (int i = 0; i < PF_CONFIG_MAX_HOSTS; i++) {
        const char *src = i < g_config.host_history_count
                              ? g_config.host_history[i].password
                              : NULL;
        char *cur = g_host_password_views[i];

        if (src == NULL || *src == '\0') {
            if (cur != NULL) {
                SecureZeroMemory(cur, strlen(cur));
                free(cur);
                g_host_password_views[i] = NULL;
            }
        } else if (cur == NULL || strcmp(cur, src) != 0) {
            char *copy = pf_utf8_dup(src);

            if (copy != NULL) {
                if (cur != NULL) {
                    SecureZeroMemory(cur, strlen(cur));
                    free(cur);
                }
                g_host_password_views[i] = copy;
            }
        }
    }
    g_snap = snap;
    LeaveCriticalSection(&g_lock);
}

/* 功能：作为控制线程入口消费命令并周期采样和发布快照，退出时停止会话与服务并保存配置。 */
static unsigned __stdcall control_thread(void *arg)
{
    (void)arg;

    for (;;) {
        app_cmd cmd;
        int have;

        EnterCriticalSection(&g_lock);
        /* Wait once, so a timeout still falls through to sampling below. */
        if (!g_stop && g_qcount == 0)
            SleepConditionVariableCS(&g_cv, &g_lock, 100);
        if (g_stop && g_qcount == 0) {
            LeaveCriticalSection(&g_lock);
            break;
        }
        if (g_qcount > 0) {
            cmd = g_queue[g_qhead];
            g_qhead = (g_qhead + 1) % PF_APP_QUEUE;
            g_qcount--;
            have = 1;
        } else {
            have = 0;
        }
        LeaveCriticalSection(&g_lock);

        if (have)
            handle_command(&cmd);

        sample_terminal();
        sample_session();
        publish_snapshot();
    }

    if (g_manager != NULL) {
        pf_forward_stop(g_manager);
        g_manager = NULL;
    }
    pf_socks_server_set_forward(NULL);
    pf_socks_server_stop();
    handle_terminal_disconnect();
    pf_sftp_disconnect();
    save_config();
    clear_session();
    sample_session();
    publish_snapshot();
    pf_log_write(PF_LOG_INFO, "控制线程已退出");
    return 0;
}

#ifdef PF_APP_TEST
/* 功能：用指定主机密钥文件初始化测试环境并启动控制线程，不从应用目录读取配置、凭据或日志。 */
int pf_app_init_test(HWND window, const wchar_t *known_hosts)
{
    unsigned thread_id;
    if (!known_hosts || !known_hosts[0]) return -1;
    wcscpy(g_test_known_hosts, known_hosts);
    pf_sftp_initialize();
    g_ui_window = window;
    pf_config_init(&g_config);
    InitializeCriticalSection(&g_lock);
    InitializeConditionVariable(&g_cv);
    publish_snapshot();
    g_thread = (HANDLE)_beginthreadex(NULL, 0, control_thread, NULL, 0, &thread_id);
    return g_thread ? 0 : -1;
}
#endif

/* 功能：初始化日志与配置，处理旧配置迁移，恢复 SOCKS5 服务并启动应用控制线程。 */
int pf_app_init(HWND window)
{
    wchar_t path[1024];
    unsigned thread_id = 0;
    int path_ok;

    pf_sftp_initialize();
    pf_log_set_level(PF_LOG_INFO);
    pf_log_set_sink(app_log_sink, window);
    g_ui_window = window;

    if (pf_log_open_default() != 0)
        pf_log_write(PF_LOG_WARN, "无法打开 portfwd.log，日志仅显示在界面");

    pf_config_init(&g_config);
    path[0] = L'\0';
    path_ok = pf_config_default_path(path, 1024) == 0;
    if (!path_ok || pf_config_load(&g_config, path) != 0) {
        pf_log_write(PF_LOG_WARN, "无法加载 cfg.ini，使用默认配置");
    }

    g_legacy_migrated = g_config.loaded_from_legacy;
    g_password_lost = g_config.password_lost;
    if (g_config.loaded_from_legacy)
        pf_log_write(PF_LOG_WARN, "检测到旧版 cfg.ini，正在迁移为 ConfigVersion=2");
    if (g_config.password_lost)
        pf_log_write(PF_LOG_WARN,
                     "旧配置中的密码无法用 DPAPI 解密，请在界面重新输入");

    if (path_ok &&
        (g_config.loaded_from_legacy || g_config.password_needs_save)) {
        if (pf_config_save(&g_config, path) == 0) {
            pf_log_write(PF_LOG_INFO,
                         "旧版配置已迁移：密码改为 DPAPI 加密，ConfigVersion=2");
            g_config.loaded_from_legacy = 0;
            g_config.password_needs_save = 0;
        } else {
            pf_log_write(PF_LOG_WARN, "旧版配置迁移写入失败");
        }
    }

    InitializeCriticalSection(&g_lock);
    InitializeConditionVariable(&g_cv);
    memset(&g_snap, 0, sizeof(g_snap));
    set_password_view(g_config.password);
    set_socks_password_view(g_config.socks_server_password);

    if (g_config.socks_server_enabled) {
        pf_socks_options options;

        memset(&options, 0, sizeof(options));
        options.enabled = 1;
        options.exit_mode = g_config.socks_server_exit;
        options.auth_mode = g_config.socks_server_auth;
        options.port = g_config.socks_server_port;
        copy_string(options.bind, sizeof(options.bind),
                    g_config.socks_server_bind);
        copy_string(options.username, sizeof(options.username),
                    g_config.socks_server_user);
        if (g_config.socks_server_password != NULL)
            copy_string(options.password, sizeof(options.password),
                        g_config.socks_server_password);
        copy_string(options.allow, sizeof(options.allow),
                    g_config.socks_server_allow);
        if (pf_socks_server_start(&options, NULL) != 0) {
            pf_socks_status status;

            pf_socks_server_get_status(&status);
            pf_log_write(PF_LOG_WARN, "SOCKS5 服务启动失败：%s", status.detail);
        }
    }
    publish_snapshot();

    g_thread = (HANDLE)_beginthreadex(NULL, 0, control_thread, NULL, 0,
                                      &thread_id);
    if (g_thread == NULL) {
        pf_log_write(PF_LOG_ERROR, "无法启动控制线程");
        return -1;
    }

    pf_log_write(PF_LOG_INFO, "界面初始化完成");
    pf_log_write(PF_LOG_INFO, "日志文件：portfwd.log（与 exe 同目录）");
    return 0;
}

/* 功能：通知并等待控制线程退出，清除密码副本，释放 SFTP 和同步资源并关闭日志。 */
void pf_app_shutdown(void)
{
    int have_lock = (g_thread != NULL);

    pf_log_write(PF_LOG_INFO, "界面关闭");

    if (have_lock) {
        EnterCriticalSection(&g_lock);
        g_stop = 1;
        WakeAllConditionVariable(&g_cv);
        LeaveCriticalSection(&g_lock);

        WaitForSingleObject(g_thread, INFINITE);
        CloseHandle(g_thread);
        g_thread = NULL;
    }

    if (g_password_view != NULL) {
        SecureZeroMemory(g_password_view, strlen(g_password_view));
        free(g_password_view);
        g_password_view = NULL;
    }
    if (g_socks_password_view != NULL) {
        SecureZeroMemory(g_socks_password_view, strlen(g_socks_password_view));
        free(g_socks_password_view);
        g_socks_password_view = NULL;
    }
    for (int i = 0; i < PF_CONFIG_MAX_HOSTS; i++) {
        if (g_host_password_views[i] != NULL) {
            SecureZeroMemory(g_host_password_views[i],
                             strlen(g_host_password_views[i]));
            free(g_host_password_views[i]);
            g_host_password_views[i] = NULL;
        }
    }
    if (have_lock)
        DeleteCriticalSection(&g_lock);

    pf_sftp_destroy();
    g_ui_window = NULL;
    pf_log_set_sink(NULL, NULL);
    pf_log_close();
}

/* 功能：在锁保护下复制最新应用状态快照，避免界面直接访问控制线程数据。 */
void pf_app_get_snapshot(pf_app_snapshot *out)
{
    if (out == NULL)
        return;
    EnterCriticalSection(&g_lock);
    *out = g_snap;
    LeaveCriticalSection(&g_lock);
}

/* 功能：加锁读取保存的登录密码并转换为 UTF-16；有密码返回 0，空密码返回 1，参数或转换错误返回 -1。 */
int pf_app_get_password(wchar_t *dst, size_t dst_cch)
{
    int rc = 1;

    if (dst == NULL || dst_cch == 0)
        return -1;
    dst[0] = L'\0';

    EnterCriticalSection(&g_lock);
    if (g_password_view != NULL && g_password_view[0] != '\0') {
        rc = pf_utf8_to_wide(g_password_view, dst, dst_cch);
        if (rc != 0) {
            dst[0] = L'\0';
            rc = -1;
        } else {
            rc = 0;
        }
    }
    LeaveCriticalSection(&g_lock);
    return rc;
}

/* 功能：加锁读取 SOCKS5 服务密码并转换为 UTF-16；有密码返回 0，空密码返回 1，参数或转换错误返回 -1。 */
int pf_app_get_socks_password(wchar_t *dst, size_t dst_cch)
{
    int rc = 1;

    if (dst == NULL || dst_cch == 0)
        return -1;
    dst[0] = L'\0';

    EnterCriticalSection(&g_lock);
    if (g_socks_password_view != NULL && g_socks_password_view[0] != '\0') {
        rc = pf_utf8_to_wide(g_socks_password_view, dst, dst_cch);
        if (rc != 0) {
            dst[0] = L'\0';
            rc = -1;
        } else {
            rc = 0;
        }
    }
    LeaveCriticalSection(&g_lock);
    return rc;
}

/* 功能：加锁读取指定地址历史记录的保存密码并转换为 UTF-16；有密码返回 0，空或索引无效返回 1。 */
int pf_app_get_host_password(int index, wchar_t *dst, size_t dst_cch)
{
    int rc = 1;

    if (dst == NULL || dst_cch == 0)
        return -1;
    dst[0] = L'\0';
    if (index < 0 || index >= PF_CONFIG_MAX_HOSTS)
        return 1;

    EnterCriticalSection(&g_lock);
    if (g_host_password_views[index] != NULL &&
        g_host_password_views[index][0] != '\0') {
        rc = pf_utf8_to_wide(g_host_password_views[index], dst, dst_cch);
        if (rc != 0) {
            dst[0] = L'\0';
            rc = -1;
        } else {
            rc = 0;
        }
    }
    LeaveCriticalSection(&g_lock);
    return rc;
}

/* 功能：复制 SOCKS5 服务设置并提交异步应用命令，输入无效或队列不可用时返回失败。 */
int pf_app_socks_server_apply(const pf_socks_options *options)
{
    app_cmd cmd;

    if (options == NULL || options->port == 0)
        return -1;

    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = APP_CMD_SOCKS_SERVER;
    cmd.socks = *options;
    if (queue_push(&cmd) != 0) {
        pf_log_write(PF_LOG_WARN, "命令队列已满，SOCKS5 设置未应用");
        return -1;
    }
    return 0;
}

/* 功能：复制连接凭据及密码并将 SSH 转发连接请求提交到控制线程队列。 */
int pf_app_connect(const pf_app_credentials *creds)
{
    app_cmd cmd;

    if (creds == NULL)
        return -1;

    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = APP_CMD_CONNECT;
    cmd.creds = *creds;
    if (creds->password != NULL && creds->password[0] != '\0') {
        cmd.password = pf_utf8_dup(creds->password);
        if (cmd.password == NULL)
            return -1;
    }
    cmd.creds.password = cmd.password;

    if (queue_push(&cmd) != 0) {
        cmd_clear(&cmd);
        return -1;
    }
    return 0;
}

/* 功能：复制凭据和密码，为独立终端或 SFTP 会话提交指定类型的连接命令。 */
static int independent_connect(const pf_app_credentials *creds, app_cmd_kind kind)
{
    app_cmd cmd = {0};
    if (creds == NULL) return -1;
    cmd.kind = kind;
    cmd.creds = *creds;
    if (creds->password && creds->password[0]) {
        cmd.password = pf_utf8_dup(creds->password);
        if (!cmd.password) return -1;
    }
    cmd.creds.password = cmd.password;
    if (queue_push(&cmd) != 0) {
        cmd_clear(&cmd);
        return -1;
    }
    return 0;
}

/* 功能：复制凭据并异步提交独立终端 SSH 连接请求。 */
int pf_app_terminal_connect(const pf_app_credentials *c) { return independent_connect(c, APP_CMD_TERMINAL_CONNECT); }
/* 功能：复制凭据并异步提交独立 SFTP 连接请求。 */
int pf_app_sftp_connect(const pf_app_credentials *c) { return independent_connect(c, APP_CMD_SFTP_CONNECT); }
/* 功能：先请求取消当前 SFTP 操作，再将断开 SFTP 会话的命令加入队列。 */
int pf_app_sftp_disconnect(void) { app_cmd cmd = {0}; cmd.kind = APP_CMD_SFTP_DISCONNECT; pf_sftp_cancel(); return queue_push(&cmd); }

/* 功能：将断开独立终端 SSH 会话的请求加入控制线程队列。 */
int pf_app_terminal_disconnect(void)
{
    app_cmd cmd = {0};
    cmd.kind = APP_CMD_TERMINAL_DISCONNECT;
    return queue_push(&cmd);
}

/* 功能：异步提交断开当前 SSH 转发会话的命令。 */
void pf_app_disconnect(void)
{
    app_cmd cmd;

    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = APP_CMD_DISCONNECT;
    if (queue_push(&cmd) != 0)
        cmd_clear(&cmd);
}

/* 功能：复制可编辑配置及密码并提交保存请求，不直接改变正在运行的会话。 */
int pf_app_save_config(const pf_app_credentials *creds)
{
    app_cmd cmd;

    if (creds == NULL)
        return -1;

    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = APP_CMD_SAVE;
    cmd.creds = *creds;
    if (creds->password != NULL && creds->password[0] != '\0') {
        cmd.password = pf_utf8_dup(creds->password);
        if (cmd.password == NULL)
            return -1;
    }
    cmd.creds.password = cmd.password;

    if (queue_push(&cmd) != 0) {
        cmd_clear(&cmd);
        return -1;
    }
    return 0;
}

/* 功能：构造并提交新增规则命令，支持远程转发、本地转发及 SOCKS5，并复制本地转发目标主机。 */
int pf_app_add_rule_ex(pf_rule_kind kind, unsigned short remote_port,
                       unsigned short local_port, const char *target_host)
{
    app_cmd cmd;

    if (kind != PF_RULE_FORWARD && kind != PF_RULE_SOCKS &&
        kind != PF_RULE_LOCAL)
        return -1;
    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = APP_CMD_RULE_ADD;
    cmd.rule.kind = kind;
    cmd.rule.remote_port = (kind == PF_RULE_SOCKS) ? 0 : remote_port;
    cmd.rule.local_port = local_port;
    if (kind == PF_RULE_LOCAL && target_host != NULL) {
        size_t n = strlen(target_host);

        if (n == 0 || n >= sizeof(cmd.rule.target_host))
            return -1;
        memcpy(cmd.rule.target_host, target_host, n + 1);
    }
    if (queue_push(&cmd) != 0)
        return -1;
    return 0;
}

/* 功能：通过扩展新增接口提交不指定目标主机的转发或 SOCKS5 规则。 */
int pf_app_add_rule(pf_rule_kind kind, unsigned short remote_port,
                    unsigned short local_port)
{
    return pf_app_add_rule_ex(kind, remote_port, local_port, NULL);
}

/* 功能：检查规则指针、索引和目标主机终止符后，提交就地更新规则的命令。 */
int pf_app_update_rule(int index, const pf_rule *rule)
{
    app_cmd cmd;

    if (rule == NULL || index < 0 ||
        memchr(rule->target_host, '\0', sizeof(rule->target_host)) == NULL)
        return -1;
    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = APP_CMD_RULE_UPDATE;
    cmd.index = index;
    cmd.rule = *rule;
    return queue_push(&cmd);
}

/* 功能：将删除指定索引规则的请求加入控制线程队列。 */
int pf_app_remove_rule(int index)
{
    app_cmd cmd;

    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = APP_CMD_RULE_REMOVE;
    cmd.index = index;
    if (queue_push(&cmd) != 0)
        return -1;
    return 0;
}

/* 功能：复制规则及其启用状态，提交在指定位置恢复已删除规则的请求。 */
int pf_app_restore_rule(int index, const pf_rule *rule, int enabled)
{
    app_cmd cmd;

    if (rule == NULL)
        return -1;
    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = APP_CMD_RULE_RESTORE;
    cmd.index = index;
    cmd.rule = *rule;
    cmd.enabled = enabled ? 1 : 0;
    if (queue_push(&cmd) != 0)
        return -1;
    return 0;
}

/* 功能：提交指定规则的运行时启用或停用请求。 */
int pf_app_set_rule_enabled(int index, int enabled)
{
    app_cmd cmd;

    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = APP_CMD_RULE_ENABLE;
    cmd.index = index;
    cmd.enabled = enabled ? 1 : 0;
    if (queue_push(&cmd) != 0)
        return -1;
    return 0;
}

/* 功能：提交批量启用或停用全部转发规则的命令。 */
int pf_app_set_all_rules(int enabled)
{
    app_cmd cmd;

    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = APP_CMD_RULE_ENABLE_ALL;
    cmd.enabled = enabled ? 1 : 0;
    if (queue_push(&cmd) != 0)
        return -1;
    return 0;
}

/* 功能：提交兼容性的 shell 启动命令；实际 shell 由独立终端在认证完成后自动启动。 */
int pf_app_shell_start(void)
{
    app_cmd cmd = {0};
    cmd.kind = APP_CMD_SHELL_START;
    return queue_push(&cmd);
}

/* 功能：校验并复制有界终端输入，附带当前会话代次提交到 shell 写入队列。 */
int pf_app_shell_write(const char *input, size_t length)
{
    app_cmd cmd = {0};
    if (input == NULL || length == 0 || length > PF_APP_SHELL_INPUT_MAX)
        return -1;
    cmd.kind = APP_CMD_SHELL_WRITE;
    cmd.generation = (unsigned)InterlockedCompareExchange(&g_terminal_generation, 0, 0);
    cmd.shell_length = length;
    cmd.shell_input = malloc(length + 1);
    if (cmd.shell_input == NULL)
        return -1;
    memcpy(cmd.shell_input, input, length);
    cmd.shell_input[length] = '\0';
    if (queue_push(&cmd) != 0) {
        cmd_clear(&cmd);
        return -1;
    }
    return 0;
}

/* 功能：校验终端列数和行数均在 1 至 1000 范围内，并提交 shell 尺寸调整请求。 */
int pf_app_shell_resize(unsigned cols, unsigned rows)
{
    app_cmd cmd = {0};
    if (cols == 0 || rows == 0 || cols > 1000 || rows > 1000)
        return -1;
    cmd.kind = APP_CMD_SHELL_RESIZE;
    cmd.cols = cols;
    cmd.rows = rows;
    return queue_push(&cmd);
}

/* 功能：附带当前终端会话代次提交 shell 中断请求，避免作用于后续会话。 */
int pf_app_shell_interrupt(void)
{
    app_cmd cmd = {0};
    cmd.kind = APP_CMD_SHELL_INTERRUPT;
    cmd.generation = (unsigned)InterlockedCompareExchange(&g_terminal_generation, 0, 0);
    return queue_push(&cmd);
}

/* 功能：复制非空远程命令并异步提交执行请求，分配失败或队列不可用时返回失败。 */
int pf_app_exec(const char *command)
{
    app_cmd cmd;

    if (command == NULL || command[0] == '\0')
        return -1;
    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = APP_CMD_EXEC;
    cmd.exec_cmd = pf_utf8_dup(command);
    if (cmd.exec_cmd == NULL)
        return -1;
    if (queue_push(&cmd) != 0) {
        cmd_clear(&cmd);
        return -1;
    }
    return 0;
}
