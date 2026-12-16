#include "config.h"

#include "legacy_rc4.h"
#include "pf_dpapi.h"
#include "util.h"

#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PF_INI_MAX_BYTES (1024 * 1024)

/* ------------------------------------------------------------------ */
/* small string helpers                                               */
/* ------------------------------------------------------------------ */

/* 功能：把 ASCII 大写字母转为小写，其他字符原样返回。 */
static int ascii_lower(int c)
{
    return (c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c;
}

/* 功能：大小写不敏感地比较指定长度的字符串 a 与以 NUL 结尾的字符串 b。 */
static int ci_eq(const char *a, size_t a_len, const char *b)
{
    size_t i, b_len = strlen(b);

    if (a_len != b_len)
        return 0;
    for (i = 0; i < a_len; i++) {
        if (ascii_lower((unsigned char)a[i]) != ascii_lower((unsigned char)b[i]))
            return 0;
    }
    return 1;
}

/* 功能：复制指定长度的字节区间并补 NUL，返回新分配的字符串。 */
static char *dup_range(const char *s, size_t n)
{
    char *out = malloc(n + 1);

    if (out == NULL)
        return NULL;
    memcpy(out, s, n);
    out[n] = '\0';
    return out;
}

/* 功能：复制子串并去掉首尾空格、制表符和回车，返回新分配的字符串。 */
static char *trimmed(const char *s, size_t n)
{
    const char *b = s, *e = s + n;

    while (b < e && (*b == ' ' || *b == '\t'))
        b++;
    while (e > b && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r'))
        e--;
    return dup_range(b, (size_t)(e - b));
}

/* ------------------------------------------------------------------ */
/* minimal INI reader over an in-memory UTF-8 document                */
/* ------------------------------------------------------------------ */

/* 功能：在内存 INI 文本中查找指定节下键的值，返回去掉首尾空白的新字符串；未找到返回 NULL。 */
static char *ini_get(const char *text, const char *section, const char *key)
{
    const char *p = text;
    int in_section = 0;

    while (*p != '\0') {
        const char *eol = strchr(p, '\n');
        const char *end = (eol != NULL) ? eol : p + strlen(p);
        const char *s = p;
        const char *e = end;

        while (e > s && (e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t'))
            e--;

        if (s < e && (*s == ';' || *s == '#')) {
            /* comment */
        } else if (s < e && *s == '[') {
            const char *close = memchr(s, ']', (size_t)(e - s));
            if (close != NULL) {
                const char *nb = s + 1;
                const char *ne = close;
                while (nb < ne && (*nb == ' ' || *nb == '\t'))
                    nb++;
                while (ne > nb && (ne[-1] == ' ' || ne[-1] == '\t'))
                    ne--;
                in_section = ci_eq(nb, (size_t)(ne - nb), section);
            }
        } else if (in_section) {
            const char *eq = memchr(s, '=', (size_t)(e - s));
            if (eq != NULL) {
                const char *kend = eq;
                while (kend > s && (kend[-1] == ' ' || kend[-1] == '\t'))
                    kend--;
                if (ci_eq(s, (size_t)(kend - s), key))
                    return trimmed(eq + 1, (size_t)(e - (eq + 1)));
            }
        }

        if (eol == NULL)
            break;
        p = eol + 1;
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* file I/O and encoding                                              */
/* ------------------------------------------------------------------ */

/* 功能：读取整个文件到内存（上限 1 MiB）；0 成功、1 文件不存在、-1 其他错误。 */
static int read_whole_file(const wchar_t *path, unsigned char **out,
                           size_t *out_len)
{
    HANDLE h;
    LARGE_INTEGER size;
    DWORD got = 0;
    unsigned char *buf;

    *out = NULL;
    *out_len = 0;

    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
            return 1;
        return -1;
    }

    if (!GetFileSizeEx(h, &size) || size.QuadPart < 0 ||
        size.QuadPart > PF_INI_MAX_BYTES) {
        CloseHandle(h);
        return -1;
    }

    buf = malloc((size_t)size.QuadPart + 1);
    if (buf == NULL) {
        CloseHandle(h);
        return -1;
    }

    if (size.QuadPart > 0 &&
        (!ReadFile(h, buf, (DWORD)size.QuadPart, &got, NULL) ||
         got != (DWORD)size.QuadPart)) {
        free(buf);
        CloseHandle(h);
        return -1;
    }
    CloseHandle(h);

    buf[got] = '\0';
    *out = buf;
    *out_len = got;
    return 0;
}

/* 功能：把指定字节序的 UTF-16 数据转换为 UTF-8 字符串，长度非偶数时失败。 */
static char *utf16_to_utf8(const unsigned char *raw, size_t len, int big_endian)
{
    size_t chars, i;
    wchar_t *wide;
    char *out;
    int n;

    if ((len & 1u) != 0)
        return NULL;
    chars = len / 2;
    wide = malloc((chars + 1) * sizeof(wchar_t));
    if (wide == NULL)
        return NULL;

    for (i = 0; i < chars; i++) {
        unsigned int lo = raw[i * 2];
        unsigned int hi = raw[i * 2 + 1];
        wide[i] = (wchar_t)(big_endian ? (lo << 8) | hi : (hi << 8) | lo);
    }
    wide[chars] = L'\0';

    n = WideCharToMultiByte(CP_UTF8, 0, wide, (int)chars + 1, NULL, 0, NULL,
                            NULL);
    if (n <= 0) {
        free(wide);
        return NULL;
    }
    out = malloc((size_t)n);
    if (out != NULL &&
        WideCharToMultiByte(CP_UTF8, 0, wide, (int)chars + 1, out, n, NULL,
                            NULL) != n) {
        free(out);
        out = NULL;
    }
    free(wide);
    return out;
}

/* 功能：把系统 ANSI 代码页数据转换为 UTF-8 字符串。 */
static char *acp_to_utf8(const unsigned char *raw, size_t len)
{
    wchar_t *wide;
    char *out;
    int wlen, n;

    wlen = MultiByteToWideChar(CP_ACP, 0, (const char *)raw, (int)len, NULL, 0);
    if (wlen <= 0)
        return NULL;
    wide = malloc(((size_t)wlen + 1) * sizeof(wchar_t));
    if (wide == NULL)
        return NULL;
    if (MultiByteToWideChar(CP_ACP, 0, (const char *)raw, (int)len, wide,
                            wlen) != wlen) {
        free(wide);
        return NULL;
    }
    wide[wlen] = L'\0';

    n = WideCharToMultiByte(CP_UTF8, 0, wide, wlen + 1, NULL, 0, NULL, NULL);
    if (n <= 0) {
        free(wide);
        return NULL;
    }
    out = malloc((size_t)n);
    if (out != NULL &&
        WideCharToMultiByte(CP_UTF8, 0, wide, wlen + 1, out, n, NULL, NULL) !=
            n) {
        free(out);
        out = NULL;
    }
    free(wide);
    return out;
}

/* 功能：根据 BOM 识别 UTF-8/UTF-16LE/UTF-16BE，无 BOM 时按系统 ACP 解码，统一输出 UTF-8。 */
static char *decode_ini(const unsigned char *raw, size_t len)
{
    if (len >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF)
        return dup_range((const char *)raw + 3, len - 3);
    if (len >= 2 && raw[0] == 0xFF && raw[1] == 0xFE)
        return utf16_to_utf8(raw + 2, len - 2, 0);
    if (len >= 2 && raw[0] == 0xFE && raw[1] == 0xFF)
        return utf16_to_utf8(raw + 2, len - 2, 1);
    return acp_to_utf8(raw, len);
}

/* ------------------------------------------------------------------ */
/* field helpers                                                      */
/* ------------------------------------------------------------------ */

/* 功能：把字符串安全复制到固定大小缓冲区，超长截断并保证 NUL 结尾。 */
static void set_string(char *dst, size_t dst_cb, const char *value)
{
    size_t n;

    if (dst == NULL || dst_cb == 0)
        return;
    if (value == NULL) {
        dst[0] = '\0';
        return;
    }
    n = strlen(value);
    if (n >= dst_cb)
        n = dst_cb - 1;
    memcpy(dst, value, n);
    dst[n] = '\0';
}

/* 功能：解析 1–65535 范围内的端口号，非法或越界时返回 0。 */
static unsigned short parse_port(const char *s)
{
    char *end = NULL;
    long v;

    if (s == NULL || *s == '\0')
        return 0;
    v = strtol(s, &end, 10);
    if (end == s || *end != '\0' || v <= 0 || v > 65535)
        return 0;
    return (unsigned short)v;
}

/* 功能：解析布尔值：仅字符串以 '1' 开头时为真。 */
static int parse_bool(const char *s)
{
    return (s != NULL && *s == '1') ? 1 : 0;
}

/* 功能：释放旧 SSH 密码并接管新的 UTF-8 字符串；空串按“无密码”处理。 */
static void set_password(pf_config *cfg, char *utf8_owned)
{
    if (cfg->password != NULL) {
        pf_secure_zero(cfg->password, strlen(cfg->password));
        free(cfg->password);
        cfg->password = NULL;
    }
    if (utf8_owned != NULL && *utf8_owned == '\0') {
        free(utf8_owned);
        return;
    }
    cfg->password = utf8_owned;
}

/* 功能：释放旧 SOCKS 服务密码并接管新的 UTF-8 字符串；空串按“无密码”处理。 */
static void set_socks_password(pf_config *cfg, char *utf8_owned)
{
    if (cfg->socks_server_password != NULL) {
        pf_secure_zero(cfg->socks_server_password,
                       strlen(cfg->socks_server_password));
        free(cfg->socks_server_password);
        cfg->socks_server_password = NULL;
    }
    if (utf8_owned != NULL && *utf8_owned == '\0') {
        free(utf8_owned);
        return;
    }
    cfg->socks_server_password = utf8_owned;
}

/* 功能：解密旧版 RC4 十六进制密码，转为 UTF-8 后设为 SSH 密码。 */
static void load_legacy_password(pf_config *cfg, const char *hex)
{
    char *plain;
    char *utf8;

    if (hex == NULL || *hex == '\0')
        return;

    plain = pf_legacy_rc4_decrypt(hex);
    if (plain == NULL)
        return;

    utf8 = pf_acp_to_utf8_dup(plain);
    pf_secure_zero(plain, strlen(plain));
    free(plain);
    if (utf8 != NULL)
        set_password(cfg, utf8);
}

/* 功能：用 DPAPI 解出 v2 格式的 SSH 密码；解密失败时置 password_lost 标记。 */
static void load_v2_password(pf_config *cfg, const char *b64)
{
    unsigned char *plain = NULL;
    size_t len = 0;
    char *utf8;

    if (b64 == NULL || *b64 == '\0')
        return;
    if (pf_dpapi_unprotect(b64, &plain, &len) != 0) {
        cfg->password_lost = 1;
        return;
    }

    utf8 = dup_range((const char *)plain, len);
    pf_secure_zero(plain, len);
    free(plain);
    if (utf8 != NULL)
        set_password(cfg, utf8);
}

/* 功能：用 DPAPI 解出 SOCKS 服务密码，失败时保持无密码。 */
static void load_socks_password(pf_config *cfg, const char *b64)
{
    unsigned char *plain = NULL;
    size_t len = 0;
    char *utf8;

    if (b64 == NULL || *b64 == '\0')
        return;
    if (pf_dpapi_unprotect(b64, &plain, &len) != 0)
        return;

    utf8 = dup_range((const char *)plain, len);
    pf_secure_zero(plain, len);
    free(plain);
    if (utf8 != NULL)
        set_socks_password(cfg, utf8);
}

/* 功能：用 DPAPI 解出某条地址历史的密码并存入记录；失败时保持无密码。 */
static void load_host_history_password(pf_host_record *rec, const char *b64)
{
    unsigned char *plain = NULL;
    size_t len = 0;

    if (rec == NULL || b64 == NULL || *b64 == '\0')
        return;
    if (pf_dpapi_unprotect(b64, &plain, &len) != 0)
        return;
    rec->password = dup_range((const char *)plain, len);
    pf_secure_zero(plain, len);
    free(plain);
}

/* ------------------------------------------------------------------ */
/* public API                                                         */
/* ------------------------------------------------------------------ */

/* 功能：将配置重置为默认值（端口 22、自动重连、主题、字体、SOCKS 默认地址等）。 */
void pf_config_init(pf_config *cfg)
{
    if (cfg == NULL)
        return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->port = 22;
    cfg->auto_reconnect = 1;
    cfg->theme = 2;
    wcscpy(cfg->terminal_font, L"Consolas");
    cfg->terminal_font_px = 12;
    cfg->terminal_highlight = 1;
    cfg->auth_mode = PF_AUTH_KEY;
    set_string(cfg->user, sizeof(cfg->user), "root");
    set_string(cfg->socks_bind, sizeof(cfg->socks_bind), "127.0.0.1");
    set_string(cfg->socks_server_bind, sizeof(cfg->socks_server_bind),
               "127.0.0.1");
    cfg->socks_server_port = 1080;
}

/* 功能：拼接可执行文件所在目录下的 cfg.ini 作为默认配置路径。 */
int pf_config_default_path(wchar_t *dst, size_t dst_cch)
{
    wchar_t dir[MAX_PATH];

    if (pf_exe_dir(dir, MAX_PATH) != 0)
        return -1;
    return pf_path_join(dst, dst_cch, dir, L"cfg.ini");
}

/* 功能：清零并释放单条地址历史中的密码。 */
static void host_record_free(pf_host_record *rec)
{
    if (rec != NULL && rec->password != NULL) {
        pf_secure_zero(rec->password, strlen(rec->password));
        free(rec->password);
        rec->password = NULL;
    }
}

/* 功能：把地址及其端口/认证方式/密钥或密码记入最近使用列表（忽略大小写去重、置顶、超限丢弃最旧项）。 */
void pf_config_record_host(pf_config *cfg, const char *host,
                           unsigned short port, pf_auth_mode auth_mode,
                           const wchar_t *key_path, const char *password)
{
    int i, found = -1;
    pf_host_record rec;

    if (cfg == NULL || host == NULL || *host == '\0')
        return;
    memset(&rec, 0, sizeof(rec));
    set_string(rec.host, sizeof(rec.host), host);
    rec.port = port != 0 ? port : 22;
    rec.auth_mode =
        auth_mode == PF_AUTH_PASSWORD ? PF_AUTH_PASSWORD : PF_AUTH_KEY;
    if (key_path != NULL) {
        wcsncpy(rec.key_path, key_path,
                sizeof(rec.key_path) / sizeof(rec.key_path[0]) - 1);
        rec.key_path[sizeof(rec.key_path) / sizeof(rec.key_path[0]) - 1] =
            L'\0';
    }
    if (password != NULL && *password != '\0') {
        rec.password = pf_utf8_dup(password);
        if (rec.password == NULL)
            return;
    }

    for (i = 0; i < cfg->host_history_count; i++) {
        if (ci_eq(cfg->host_history[i].host,
                  strlen(cfg->host_history[i].host), host)) {
            found = i;
            break;
        }
    }
    if (found == 0) {
        host_record_free(&cfg->host_history[0]);
        cfg->host_history[0] = rec;
        return;
    }
    if (found > 0) {
        host_record_free(&cfg->host_history[found]);
        for (i = found; i > 0; i--)
            cfg->host_history[i] = cfg->host_history[i - 1];
        cfg->host_history[0] = rec;
        return;
    }
    if (cfg->host_history_count < PF_CONFIG_MAX_HOSTS) {
        for (i = cfg->host_history_count; i > 0; i--)
            cfg->host_history[i] = cfg->host_history[i - 1];
        cfg->host_history_count++;
    } else {
        host_record_free(&cfg->host_history[PF_CONFIG_MAX_HOSTS - 1]);
        for (i = PF_CONFIG_MAX_HOSTS - 1; i > 0; i--)
            cfg->host_history[i] = cfg->host_history[i - 1];
    }
    cfg->host_history[0] = rec;
}

/* 功能：校验参数并追加一条规则（本地转发可指定目标主机），成功返回 0。 */
int pf_config_add_rule_ex(pf_config *cfg, pf_rule_kind kind,
                          unsigned short remote_port, unsigned short local_port,
                          const char *target_host)
{
    pf_rule *r;

    if (cfg == NULL || cfg->rule_count >= PF_CONFIG_MAX_RULES)
        return -1;
    if (kind != PF_RULE_FORWARD && kind != PF_RULE_SOCKS &&
        kind != PF_RULE_LOCAL)
        return -1;
    if (local_port == 0)
        return -1;
    if ((kind == PF_RULE_FORWARD || kind == PF_RULE_LOCAL) && remote_port == 0)
        return -1;

    r = &cfg->rules[cfg->rule_count++];
    memset(r, 0, sizeof(*r));
    r->kind = kind;
    r->remote_port = (kind == PF_RULE_SOCKS) ? 0 : remote_port;
    r->local_port = local_port;
    if (kind == PF_RULE_LOCAL)
        set_string(r->target_host, sizeof(r->target_host),
                   (target_host != NULL && *target_host != '\0')
                       ? target_host
                       : "127.0.0.1");
    return 0;
}

/* 功能：按默认目标主机追加一条规则，兼容旧版调用方式。 */
int pf_config_add_rule(pf_config *cfg, pf_rule_kind kind,
                       unsigned short remote_port, unsigned short local_port)
{
    return pf_config_add_rule_ex(cfg, kind, remote_port, local_port, NULL);
}

/* 功能：删除指定下标的规则，并把后续规则前移。 */
int pf_config_remove_rule(pf_config *cfg, int index)
{
    if (cfg == NULL || index < 0 || index >= cfg->rule_count)
        return -1;
    if (index + 1 < cfg->rule_count) {
        memmove(&cfg->rules[index], &cfg->rules[index + 1],
                (size_t)(cfg->rule_count - index - 1) * sizeof(pf_rule));
    }
    cfg->rule_count--;
    return 0;
}

/* 功能：校验新参数并替换指定下标的规则，成功返回 0。 */
int pf_config_set_rule(pf_config *cfg, int index, pf_rule_kind kind,
                       unsigned short remote_port, unsigned short local_port,
                       const char *target_host)
{
    pf_rule rule;

    if (cfg == NULL || index < 0 || index >= cfg->rule_count)
        return -1;
    if (kind != PF_RULE_FORWARD && kind != PF_RULE_SOCKS &&
        kind != PF_RULE_LOCAL)
        return -1;
    if (local_port == 0)
        return -1;
    if ((kind == PF_RULE_FORWARD || kind == PF_RULE_LOCAL) && remote_port == 0)
        return -1;

    memset(&rule, 0, sizeof(rule));
    rule.kind = kind;
    rule.remote_port = (kind == PF_RULE_SOCKS) ? 0 : remote_port;
    rule.local_port = local_port;
    if (kind == PF_RULE_LOCAL)
        set_string(rule.target_host, sizeof(rule.target_host),
                   (target_host != NULL && *target_host != '\0')
                       ? target_host
                       : "127.0.0.1");
    cfg->rules[index] = rule;
    return 0;
}

/* 功能：读取并解析 INI：先清空配置，再填充字段、密码和规则；文件不存在时保留默认值。 */
int pf_config_load(pf_config *cfg, const wchar_t *ini_path)
{
    unsigned char *raw = NULL;
    size_t raw_len = 0;
    char *text = NULL;
    char *v;
    int rc, i, version;
    int auth_explicit = 0;

    if (cfg == NULL || ini_path == NULL)
        return -1;

    pf_config_free(cfg);
    pf_config_init(cfg);

    rc = read_whole_file(ini_path, &raw, &raw_len);
    if (rc == 1)
        return 0; /* fresh install: defaults */
    if (rc != 0)
        return -1;

    text = decode_ini(raw, raw_len);
    free(raw);
    if (text == NULL)
        return -1;

    v = ini_get(text, PF_CONFIG_SECTION, "ConfigVersion");
    version = (v != NULL) ? atoi(v) : 0;
    free(v);

    v = ini_get(text, PF_CONFIG_SECTION, "SSHIp");
    if (v != NULL) {
        set_string(cfg->host, sizeof(cfg->host), v);
        free(v);
    }

    v = ini_get(text, PF_CONFIG_SECTION, "SSHPort");
    if (v != NULL) {
        unsigned short port = parse_port(v);
        if (port != 0)
            cfg->port = port;
        free(v);
    }

    v = ini_get(text, PF_CONFIG_SECTION, "SSHUser");
    if (v != NULL) {
        if (*v != '\0')
            set_string(cfg->user, sizeof(cfg->user), v);
        free(v);
    }

    v = ini_get(text, PF_CONFIG_SECTION, "SSHPriKey");
    if (v != NULL) {
        if (pf_utf8_to_wide(v, cfg->key_path, 1024) != 0)
            cfg->key_path[0] = L'\0';
        free(v);
    }

    v = ini_get(text, PF_CONFIG_SECTION, "SocksBind");
    if (v != NULL) {
        if (*v != '\0')
            set_string(cfg->socks_bind, sizeof(cfg->socks_bind), v);
        free(v);
    }

    v = ini_get(text, PF_CONFIG_SECTION, "SocksServer");
    if (v != NULL) {
        cfg->socks_server_enabled = parse_bool(v);
        free(v);
    }

    v = ini_get(text, PF_CONFIG_SECTION, "SocksServerBind");
    if (v != NULL) {
        if (*v != '\0')
            set_string(cfg->socks_server_bind, sizeof(cfg->socks_server_bind),
                       v);
        free(v);
    }

    v = ini_get(text, PF_CONFIG_SECTION, "SocksServerPort");
    if (v != NULL) {
        unsigned short port = parse_port(v);
        if (port != 0)
            cfg->socks_server_port = port;
        free(v);
    }

    v = ini_get(text, PF_CONFIG_SECTION, "SocksServerExit");
    if (v != NULL) {
        cfg->socks_server_exit =
            (ascii_lower((unsigned char)v[0]) == 'd') ? 1 : 0;
        free(v);
    }

    v = ini_get(text, PF_CONFIG_SECTION, "SocksServerAuth");
    if (v != NULL) {
        cfg->socks_server_auth =
            (ascii_lower((unsigned char)v[0]) == 'p') ? 1 : 0;
        free(v);
    }

    v = ini_get(text, PF_CONFIG_SECTION, "SocksServerUser");
    if (v != NULL) {
        set_string(cfg->socks_server_user, sizeof(cfg->socks_server_user), v);
        free(v);
    }

    v = ini_get(text, PF_CONFIG_SECTION, "SocksServerAllow");
    if (v != NULL) {
        set_string(cfg->socks_server_allow, sizeof(cfg->socks_server_allow), v);
        free(v);
    }

    v = ini_get(text, PF_CONFIG_SECTION, "SocksServerPassEnc");
    if (v != NULL) {
        load_socks_password(cfg, v);
        free(v);
    }

    v = ini_get(text, PF_CONFIG_SECTION, "StartMinimized");
    if (v != NULL) {
        cfg->start_minimized = parse_bool(v);
        free(v);
    }

    v = ini_get(text, PF_CONFIG_SECTION, "AutoStart");
    if (v != NULL) {
        cfg->autostart = parse_bool(v);
        free(v);
    }

    v = ini_get(text, PF_CONFIG_SECTION, "AutoReconnect");
    if (v != NULL) {
        if (*v != '\0')
            cfg->auto_reconnect = parse_bool(v);
        free(v);
    }

    v = ini_get(text, PF_CONFIG_SECTION, "Theme");
    if (v != NULL) {
        if (*v != '\0') {
            cfg->theme = atoi(v);
            if (cfg->theme < 0)
                cfg->theme = 0;
            if (cfg->theme > 2)
                cfg->theme = 2;
        }
        free(v);
    }

    v = ini_get(text, PF_CONFIG_SECTION, "TerminalFont");
    if (v != NULL) {
        wchar_t font[LF_FACESIZE];
        if (pf_utf8_to_wide(v, font, LF_FACESIZE) == 0 && font[0] != L'\0')
            wcsncpy(cfg->terminal_font, font, LF_FACESIZE - 1);
        free(v);
    }

    v = ini_get(text, PF_CONFIG_SECTION, "TerminalFontPx");
    if (v != NULL) {
        int px = atoi(v);
        if (px >= 12 && px <= 48)
            cfg->terminal_font_px = px;
        free(v);
    }

    v = ini_get(text, PF_CONFIG_SECTION, "TerminalHighlight");
    if (v != NULL) {
        cfg->terminal_highlight = parse_bool(v);
        free(v);
    }
    v = ini_get(text, PF_CONFIG_SECTION, "TerminalScheme");
    if (v != NULL) {
        if (strcmp(v, "0") == 0 || strcmp(v, "1") == 0)
            cfg->terminal_scheme = atoi(v);
        free(v);
    }

    v = ini_get(text, PF_CONFIG_SECTION, "AuthMode");
    if (v != NULL) {
        if (*v != '\0') {
            cfg->auth_mode = (ascii_lower((unsigned char)v[0]) == 'p')
                                 ? PF_AUTH_PASSWORD
                                 : PF_AUTH_KEY;
            auth_explicit = 1;
        }
        free(v);
    }

    if (version >= PF_CONFIG_VERSION) {
        v = ini_get(text, PF_CONFIG_SECTION, "SSHPassEnc");
        if (v != NULL) {
            load_v2_password(cfg, v);
            free(v);
        }
    } else {
        cfg->loaded_from_legacy = 1;
        v = ini_get(text, PF_CONFIG_SECTION, "SSHPass");
        if (v != NULL) {
            load_legacy_password(cfg, v);
            if (cfg->password != NULL)
                cfg->password_needs_save = 1;
            free(v);
        }
    }

    /* Files written before AuthMode existed chose password auth whenever a
       password was present. */
    if (!auth_explicit && cfg->password != NULL)
        cfg->auth_mode = PF_AUTH_PASSWORD;

    for (i = 0; i < PF_CONFIG_MAX_HOSTS; i++) {
        char key[40];
        char *hv;
        char *hv_port;
        char *hv_auth;
        char *hv_key;
        char *hv_pass;
        pf_host_record *rec;
        int match_current;

        snprintf(key, sizeof(key), "HostHistory%d", i);
        hv = ini_get(text, PF_CONFIG_SECTION, key);
        if (hv == NULL)
            break;
        if (*hv == '\0') {
            free(hv);
            continue;
        }
        rec = &cfg->host_history[cfg->host_history_count];
        memset(rec, 0, sizeof(*rec));
        match_current = ci_eq(cfg->host, strlen(cfg->host), hv);
        set_string(rec->host, sizeof(rec->host), hv);
        free(hv);

        snprintf(key, sizeof(key), "HostHistoryPort%d", i);
        hv_port = ini_get(text, PF_CONFIG_SECTION, key);
        rec->port = hv_port != NULL ? parse_port(hv_port) : 0;
        if (rec->port == 0)
            rec->port = match_current && cfg->port != 0 ? cfg->port : 22;
        free(hv_port);

        snprintf(key, sizeof(key), "HostHistoryAuth%d", i);
        hv_auth = ini_get(text, PF_CONFIG_SECTION, key);
        if (hv_auth != NULL && *hv_auth != '\0')
            rec->auth_mode = ascii_lower((unsigned char)hv_auth[0]) == 'p'
                                 ? PF_AUTH_PASSWORD
                                 : PF_AUTH_KEY;
        else
            rec->auth_mode = match_current ? cfg->auth_mode : PF_AUTH_KEY;
        free(hv_auth);

        snprintf(key, sizeof(key), "HostHistoryKey%d", i);
        hv_key = ini_get(text, PF_CONFIG_SECTION, key);
        if (hv_key != NULL) {
            if (pf_utf8_to_wide(hv_key, rec->key_path, 1024) != 0)
                rec->key_path[0] = L'\0';
        } else if (match_current) {
            wcscpy(rec->key_path, cfg->key_path);
        }
        free(hv_key);

        snprintf(key, sizeof(key), "HostHistoryPassEnc%d", i);
        hv_pass = ini_get(text, PF_CONFIG_SECTION, key);
        if (hv_pass != NULL) {
            load_host_history_password(rec, hv_pass);
        } else if (match_current && cfg->password != NULL) {
            rec->password = pf_utf8_dup(cfg->password);
        }
        free(hv_pass);
        cfg->host_history_count++;
    }
    if (cfg->host_history_count == 0 && cfg->host[0] != '\0')
        pf_config_record_host(cfg, cfg->host, cfg->port, cfg->auth_mode,
                              cfg->key_path, cfg->password);

    for (i = 0; i < PF_CONFIG_MAX_RULES; i++) {
        char key[32];
        char *rv, *lv, *mv, *tv;
        unsigned short remote, local;
        int local_mode;

        snprintf(key, sizeof(key), "RemotePort%d", i);
        rv = ini_get(text, PF_CONFIG_SECTION, key);
        snprintf(key, sizeof(key), "LocalPort%d", i);
        lv = ini_get(text, PF_CONFIG_SECTION, key);

        if (rv == NULL || lv == NULL) {
            free(rv);
            free(lv);
            break;
        }

        snprintf(key, sizeof(key), "ForwardMode%d", i);
        mv = ini_get(text, PF_CONFIG_SECTION, key);
        local_mode = mv != NULL && ascii_lower((unsigned char)mv[0]) == 'l';
        free(mv);

        snprintf(key, sizeof(key), "TargetHost%d", i);
        tv = ini_get(text, PF_CONFIG_SECTION, key);

        remote = parse_port(rv);
        local = parse_port(lv);
        if (local_mode)
            pf_config_add_rule_ex(cfg, PF_RULE_LOCAL, remote, local, tv);
        else if (*rv == '\0')
            pf_config_add_rule(cfg, PF_RULE_SOCKS, 0, local);
        else
            pf_config_add_rule(cfg, PF_RULE_FORWARD, remote, local);

        free(tv);
        free(rv);
        free(lv);
    }

    free(text);
    return 0;
}

/* 功能：按 printf 格式向文件写一行，失败返回 -1。 */
static int write_line(FILE *f, const char *fmt, ...)
{
    va_list ap;
    int rc;

    va_start(ap, fmt);
    rc = vfprintf(f, fmt, ap);
    va_end(ap);
    return (rc >= 0) ? 0 : -1;
}

/* 功能：用 DPAPI 加密密码后以 UTF-8 BOM 写入临时 INI，再原子替换目标文件。 */
int pf_config_save(const pf_config *cfg, const wchar_t *ini_path)
{
    wchar_t tmp_path[1024 + 8];
    FILE *f = NULL;
    char *b64 = NULL;
    char *socks_b64 = NULL;
    char *host_b64[PF_CONFIG_MAX_HOSTS] = {0};
    char *key_utf8 = NULL;
    int i, rc = -1;

    if (cfg == NULL || ini_path == NULL)
        return -1;
    if (wcslen(ini_path) + 8 >= sizeof(tmp_path) / sizeof(tmp_path[0]))
        return -1;
    wcscpy(tmp_path, ini_path);
    wcscat(tmp_path, L".tmp");

    if (cfg->password != NULL && *cfg->password != '\0') {
        if (pf_dpapi_protect(cfg->password, strlen(cfg->password), &b64) != 0)
            return -1;
    }
    if (cfg->socks_server_password != NULL &&
        *cfg->socks_server_password != '\0') {
        if (pf_dpapi_protect(cfg->socks_server_password,
                             strlen(cfg->socks_server_password),
                             &socks_b64) != 0) {
            if (b64 != NULL) {
                pf_secure_zero(b64, strlen(b64));
                free(b64);
            }
            return -1;
        }
    }
    for (i = 0; i < cfg->host_history_count && i < PF_CONFIG_MAX_HOSTS; i++) {
        const char *pw = cfg->host_history[i].password;

        if (pw != NULL && *pw != '\0' &&
            pf_dpapi_protect(pw, strlen(pw), &host_b64[i]) != 0)
            goto out;
    }

    key_utf8 = pf_wide_to_utf8_dup(cfg->key_path);
    if (key_utf8 == NULL)
        key_utf8 = pf_utf8_dup("");

    f = _wfopen(tmp_path, L"wb");
    if (f == NULL)
        goto out;

    /* Mark the file as UTF-8: the password blob is ASCII but the key path
       may contain non-ASCII characters. */
    if (fwrite("\xEF\xBB\xBF", 1, 3, f) != 3)
        goto out;

    if (write_line(f, "[%s]\r\n", PF_CONFIG_SECTION) != 0 ||
        write_line(f, "ConfigVersion=%d\r\n", PF_CONFIG_VERSION) != 0 ||
        write_line(f, "SSHIp=%s\r\n", cfg->host) != 0 ||
        write_line(f, "SSHPort=%u\r\n", (unsigned)cfg->port) != 0 ||
        write_line(f, "SSHUser=%s\r\n", cfg->user) != 0)
        goto out;

    for (i = 0; i < cfg->host_history_count && i < PF_CONFIG_MAX_HOSTS; i++) {
        const pf_host_record *h = &cfg->host_history[i];
        char *history_key = pf_wide_to_utf8_dup(h->key_path);

        if (history_key == NULL)
            history_key = pf_utf8_dup("");
        if (history_key == NULL ||
            write_line(f, "HostHistory%d=%s\r\n", i, h->host) != 0 ||
            write_line(f, "HostHistoryPort%d=%u\r\n", i,
                       (unsigned)(h->port != 0 ? h->port : 22)) != 0 ||
            write_line(f, "HostHistoryAuth%d=%s\r\n", i,
                       h->auth_mode == PF_AUTH_PASSWORD ? "password"
                                                        : "key") != 0 ||
            write_line(f, "HostHistoryKey%d=%s\r\n", i, history_key) != 0) {
            free(history_key);
            goto out;
        }
        free(history_key);
        if (host_b64[i] != NULL &&
            write_line(f, "HostHistoryPassEnc%d=%s\r\n", i, host_b64[i]) != 0)
            goto out;
    }

    if (b64 != NULL && write_line(f, "SSHPassEnc=%s\r\n", b64) != 0)
        goto out;
    if (socks_b64 != NULL &&
        write_line(f, "SocksServerPassEnc=%s\r\n", socks_b64) != 0)
        goto out;

    if (write_line(f, "SSHPriKey=%s\r\n", key_utf8) != 0 ||
        write_line(f, "AuthMode=%s\r\n",
                   cfg->auth_mode == PF_AUTH_PASSWORD ? "password" : "key") !=
            0 ||
        write_line(f, "SocksBind=%s\r\n", cfg->socks_bind) != 0 ||
        write_line(f, "SocksServer=%d\r\n", cfg->socks_server_enabled ? 1 : 0) !=
            0 ||
        write_line(f, "SocksServerBind=%s\r\n", cfg->socks_server_bind) != 0 ||
        write_line(f, "SocksServerPort=%u\r\n",
                   (unsigned)cfg->socks_server_port) != 0 ||
        write_line(f, "SocksServerExit=%s\r\n",
                   cfg->socks_server_exit ? "direct" : "ssh") != 0 ||
        write_line(f, "SocksServerAuth=%s\r\n",
                   cfg->socks_server_auth ? "password" : "none") != 0 ||
        write_line(f, "SocksServerUser=%s\r\n", cfg->socks_server_user) != 0 ||
        write_line(f, "SocksServerAllow=%s\r\n", cfg->socks_server_allow) != 0 ||
        write_line(f, "StartMinimized=%d\r\n", cfg->start_minimized ? 1 : 0) !=
            0 ||
        write_line(f, "AutoStart=%d\r\n", cfg->autostart ? 1 : 0) != 0 ||
        write_line(f, "AutoReconnect=%d\r\n",
                   cfg->auto_reconnect ? 1 : 0) != 0 ||
        write_line(f, "Theme=%d\r\n", cfg->theme) != 0)
        goto out;

    {
        char *terminal_font = pf_wide_to_utf8_dup(cfg->terminal_font);
        if (terminal_font == NULL)
            terminal_font = pf_utf8_dup("Consolas");
        if (terminal_font == NULL ||
            write_line(f, "TerminalFont=%s\r\n", terminal_font) != 0 ||
            write_line(f, "TerminalFontPx=%d\r\n", cfg->terminal_font_px) != 0 ||
            write_line(f, "TerminalHighlight=%d\r\n", cfg->terminal_highlight) != 0 ||
            write_line(f, "TerminalScheme=%d\r\n", cfg->terminal_scheme) != 0) {
            free(terminal_font);
            goto out;
        }
        free(terminal_font);
    }

    for (i = 0; i < cfg->rule_count; i++) {
        const pf_rule *r = &cfg->rules[i];
        if (r->kind == PF_RULE_SOCKS) {
            if (write_line(f, "RemotePort%d=\r\n", i) != 0 ||
                write_line(f, "LocalPort%d=%u\r\n", i,
                           (unsigned)r->local_port) != 0)
                goto out;
        } else if (r->kind == PF_RULE_LOCAL) {
            if (write_line(f, "RemotePort%d=%u\r\n", i,
                           (unsigned)r->remote_port) != 0 ||
                write_line(f, "LocalPort%d=%u\r\n", i,
                           (unsigned)r->local_port) != 0 ||
                write_line(f, "ForwardMode%d=local\r\n", i) != 0 ||
                write_line(f, "TargetHost%d=%s\r\n", i,
                           r->target_host[0] ? r->target_host
                                             : "127.0.0.1") != 0)
                goto out;
        } else {
            if (write_line(f, "RemotePort%d=%u\r\n", i,
                           (unsigned)r->remote_port) != 0 ||
                write_line(f, "LocalPort%d=%u\r\n", i,
                           (unsigned)r->local_port) != 0)
                goto out;
        }
    }

    {
        int flush_failed = fflush(f) != 0;
        int close_failed = fclose(f) != 0;
        f = NULL;
        if (flush_failed || close_failed)
            goto out;
    }

    if (!MoveFileExW(tmp_path, ini_path,
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        goto out;

    rc = 0;

out:
    if (f != NULL)
        fclose(f);
    if (rc != 0)
        DeleteFileW(tmp_path);
    if (b64 != NULL) {
        pf_secure_zero(b64, strlen(b64));
        free(b64);
    }
    if (socks_b64 != NULL) {
        pf_secure_zero(socks_b64, strlen(socks_b64));
        free(socks_b64);
    }
    for (i = 0; i < PF_CONFIG_MAX_HOSTS; i++) {
        if (host_b64[i] != NULL) {
            pf_secure_zero(host_b64[i], strlen(host_b64[i]));
            free(host_b64[i]);
        }
    }
    free(key_utf8);
    return rc;
}

/* 功能：清零并释放配置中的密码字段，最后清零整个配置结构。 */
void pf_config_free(pf_config *cfg)
{
    int i;

    if (cfg == NULL)
        return;
    if (cfg->password != NULL) {
        pf_secure_zero(cfg->password, strlen(cfg->password));
        free(cfg->password);
        cfg->password = NULL;
    }
    if (cfg->socks_server_password != NULL) {
        pf_secure_zero(cfg->socks_server_password,
                       strlen(cfg->socks_server_password));
        free(cfg->socks_server_password);
        cfg->socks_server_password = NULL;
    }
    for (i = 0; i < PF_CONFIG_MAX_HOSTS; i++)
        host_record_free(&cfg->host_history[i]);
    pf_secure_zero(cfg, sizeof(*cfg));
}