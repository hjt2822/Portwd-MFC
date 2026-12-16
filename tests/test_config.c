#include "config.h"

#include "legacy_rc4.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

static int failures;
static wchar_t g_dir[MAX_PATH];
static wchar_t g_ini[MAX_PATH];

static void check(int cond, const char *what)
{
    if (cond) {
        printf("ok   %s\n", what);
    } else {
        printf("FAIL %s\n", what);
        failures++;
    }
}

static void append_uint(wchar_t *dst, unsigned long v)
{
    wchar_t tmp[24];
    int i = 0;

    if (v == 0)
        tmp[i++] = L'0';
    while (v > 0) {
        tmp[i++] = (wchar_t)(L'0' + (v % 10));
        v /= 10;
    }
    while (i > 0)
        *dst++ = tmp[--i];
    *dst = L'\0';
}

static void make_temp_dir(void)
{
    wchar_t pid[24];

    GetTempPathW(MAX_PATH, g_dir); /* ends with a backslash */
    wcscat(g_dir, L"pf_config_");
    append_uint(pid, (unsigned long)GetCurrentProcessId());
    wcscat(g_dir, pid);
    CreateDirectoryW(g_dir, NULL);

    wcscpy(g_ini, g_dir);
    wcscat(g_ini, L"\\cfg.ini");
}

static void remove_file(void)
{
    DeleteFileW(g_ini);
}

/* Writes bytes as-is (the legacy file is ANSI, like TIniFile produces). */
static void write_legacy_ini(const char *password_hex)
{
    FILE *f = _wfopen(g_ini, L"wb");

    if (f == NULL) {
        printf("FAIL cannot create %ls\n", g_ini);
        failures++;
        return;
    }
    fprintf(f,
            "[frmMain]\r\n"
            "SSHIp=192.0.2.10\r\n"
            "SSHPort=2222\r\n"
            "SSHPass=%s\r\n"
            "SSHPriKey=C:\\keys\\id_ed25519\r\n"
            "SSHPubKey=DEADBEEF\r\n"
            "RemotePort0=\r\n"
            "LocalPort0=1080\r\n"
            "RemotePort1=8080\r\n"
            "LocalPort1=80\r\n",
            password_hex);
    fclose(f);
}

static char *read_whole(const wchar_t *path)
{
    FILE *f = _wfopen(path, L"rb");
    long n;
    char *buf;

    if (f == NULL)
        return NULL;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = malloc((size_t)n + 1);
    if (buf != NULL && fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        buf = NULL;
    }
    if (buf != NULL)
        buf[n] = '\0';
    fclose(f);
    return buf;
}

static char *dup_utf8(const char *s)
{
    size_t n = strlen(s) + 1;
    char *out = malloc(n);

    if (out != NULL)
        memcpy(out, s, n);
    return out;
}

int main(void)
{
    pf_config cfg;
    char *hex;
    char *text;
    int i;

    make_temp_dir();
    remove_file();

    /* missing file -> defaults */
    pf_config_init(&cfg);
    check(pf_config_load(&cfg, g_ini) == 0, "missing file loads as defaults");
    check(cfg.port == 22 && strcmp(cfg.user, "root") == 0 &&
              strcmp(cfg.socks_bind, "127.0.0.1") == 0,
          "defaults: port 22 / root / loopback");
    check(cfg.rule_count == 0 && cfg.loaded_from_legacy == 0,
          "defaults: no rules, not legacy");
    pf_config_free(&cfg);

    /* legacy cfg written by the Delphi build */
    hex = pf_legacy_rc4_encrypt("s3cret");
    check(hex != NULL, "encrypt legacy password");
    write_legacy_ini(hex);
    free(hex);

    pf_config_init(&cfg);
    check(pf_config_load(&cfg, g_ini) == 0, "legacy file loads");
    check(cfg.loaded_from_legacy == 1, "legacy detected");
    check(cfg.password_needs_save == 1, "legacy password marked for re-save");
    check(cfg.password != NULL && strcmp(cfg.password, "s3cret") == 0,
          "legacy RC4 password decrypted");
    check(strcmp(cfg.host, "192.0.2.10") == 0 && cfg.port == 2222,
          "legacy host/port");
    check(wcscmp(cfg.key_path, L"C:\\keys\\id_ed25519") == 0, "legacy key path");
    check(cfg.host_history_count == 1 &&
              strcmp(cfg.host_history[0].host, "192.0.2.10") == 0 &&
              cfg.host_history[0].port == 2222 &&
              cfg.host_history[0].auth_mode == PF_AUTH_PASSWORD &&
              wcscmp(cfg.host_history[0].key_path, L"C:\\keys\\id_ed25519") ==
                  0 &&
              cfg.host_history[0].password != NULL &&
              strcmp(cfg.host_history[0].password, "s3cret") == 0,
          "legacy config seeds host history with current credentials");
    check(cfg.rule_count == 2, "legacy rule count");
    check(cfg.rules[0].kind == PF_RULE_SOCKS && cfg.rules[0].local_port == 1080,
          "empty RemotePort0 becomes SOCKS on 1080");
    check(cfg.rules[1].kind == PF_RULE_FORWARD &&
              cfg.rules[1].remote_port == 8080 &&
              cfg.rules[1].local_port == 80,
          "forward rule 8080 -> 80");

    /* save migrates to v2 */
    check(pf_config_save(&cfg, g_ini) == 0, "save v2");

    text = read_whole(g_ini);
    check(text != NULL, "saved file readable");
    if (text != NULL) {
        check(strstr(text, "ConfigVersion=2") != NULL, "v2 marker written");
        check(strstr(text, "SSHPassEnc=") != NULL, "DPAPI blob written");
        check(strstr(text, "\r\nSSHPass=") == NULL, "RC4 field removed");
        check(strstr(text, "SSHPubKey") == NULL, "obfuscated pubkey dropped");
        free(text);
    }
    pf_config_free(&cfg);

    pf_config_init(&cfg);
    check(pf_config_load(&cfg, g_ini) == 0, "v2 file reloads");
    check(cfg.loaded_from_legacy == 0, "v2 not legacy");
    check(cfg.password != NULL && strcmp(cfg.password, "s3cret") == 0,
          "v2 password roundtrip");
    check(cfg.rule_count == 2 && cfg.rules[1].remote_port == 8080,
          "v2 rules roundtrip");
    pf_config_free(&cfg);

    /* unicode password and key path survive a save/load cycle */
    pf_config_init(&cfg);
    cfg.password = dup_utf8("\xE5\xAF\x86\xE7\xA0\x81" "42");
    wcscpy(cfg.key_path, L"C:\\\x5BC6\x94A5\\id_ed25519");
    wcscpy(cfg.terminal_font, L"Cascadia Mono");
    cfg.terminal_font_px = 16;
    cfg.terminal_highlight = 0;
    cfg.terminal_scheme = 1;
    cfg.start_minimized = 1;
    check(pf_config_save(&cfg, g_ini) == 0, "save unicode");
    pf_config_free(&cfg);

    pf_config_init(&cfg);
    check(pf_config_load(&cfg, g_ini) == 0, "load unicode");
    check(cfg.password != NULL &&
              strcmp(cfg.password, "\xE5\xAF\x86\xE7\xA0\x81" "42") == 0,
          "unicode password roundtrip");
    check(wcscmp(cfg.key_path, L"C:\\\x5BC6\x94A5\\id_ed25519") == 0,
          "unicode key path roundtrip");
    check(cfg.start_minimized == 1, "start_minimized roundtrip");
    check(wcscmp(cfg.terminal_font, L"Cascadia Mono") == 0 &&
              cfg.terminal_font_px == 16,
          "terminal font settings roundtrip");
    check(cfg.terminal_highlight == 0 && cfg.terminal_scheme == 1,
          "terminal highlight and scheme roundtrip");
    pf_config_free(&cfg);

    /* recent server addresses: each address keeps its own endpoint credentials */
    remove_file();
    pf_config_init(&cfg);
    pf_config_record_host(&cfg, "alpha.example", 2222, PF_AUTH_PASSWORD, L"",
                          "alpha-secret");
    pf_config_record_host(&cfg, "beta.example", 2200, PF_AUTH_KEY,
                          L"C:\\keys\\beta", NULL);
    pf_config_record_host(&cfg, "ALPHA.example", 2202, PF_AUTH_PASSWORD,
                          L"C:\\keys\\alpha", "new-alpha-secret");
    check(cfg.host_history_count == 2 &&
              strcmp(cfg.host_history[0].host, "ALPHA.example") == 0 &&
              strcmp(cfg.host_history[1].host, "beta.example") == 0,
          "host history dedupes and moves the reused address to front");
    check(cfg.host_history[0].port == 2202 &&
              cfg.host_history[0].auth_mode == PF_AUTH_PASSWORD &&
              wcscmp(cfg.host_history[0].key_path, L"C:\\keys\\alpha") == 0 &&
              cfg.host_history[0].password != NULL &&
              strcmp(cfg.host_history[0].password, "new-alpha-secret") == 0,
          "re-recorded address updates its matching credentials");
    check(cfg.host_history[1].port == 2200 &&
              cfg.host_history[1].auth_mode == PF_AUTH_KEY &&
              wcscmp(cfg.host_history[1].key_path, L"C:\\keys\\beta") == 0 &&
              cfg.host_history[1].password == NULL,
          "other address keeps its own key credentials");
    for (i = 0; i < PF_CONFIG_MAX_HOSTS + 2; i++) {
        char host[32];
        char password[32];

        snprintf(host, sizeof(host), "h%d.example", i);
        snprintf(password, sizeof(password), "pw-%d", i);
        pf_config_record_host(&cfg, host, (unsigned short)(2200 + i),
                              (i % 2) ? PF_AUTH_PASSWORD : PF_AUTH_KEY,
                              L"C:\\keys\\h",
                              (i % 2) ? password : NULL);
    }
    check(cfg.host_history_count == PF_CONFIG_MAX_HOSTS &&
              strcmp(cfg.host_history[0].host, "h9.example") == 0 &&
              cfg.host_history[0].port == 2209 &&
              cfg.host_history[0].auth_mode == PF_AUTH_PASSWORD &&
              cfg.host_history[0].password != NULL &&
              strcmp(cfg.host_history[0].password, "pw-9") == 0 &&
              strcmp(cfg.host_history[1].host, "h8.example") == 0 &&
              cfg.host_history[1].auth_mode == PF_AUTH_KEY &&
              cfg.host_history[1].password == NULL,
          "host history keeps newest entries with matching credentials");
    check(pf_config_save(&cfg, g_ini) == 0, "save host history");
    pf_config_free(&cfg);
    text = read_whole(g_ini);
    check(text != NULL && strstr(text, "pw-9") == NULL,
          "host history passwords are encrypted on disk");
    free(text);
    pf_config_init(&cfg);
    check(pf_config_load(&cfg, g_ini) == 0 &&
              cfg.host_history_count == PF_CONFIG_MAX_HOSTS &&
              strcmp(cfg.host_history[0].host, "h9.example") == 0 &&
              cfg.host_history[0].port == 2209 &&
              cfg.host_history[0].auth_mode == PF_AUTH_PASSWORD &&
              cfg.host_history[0].password != NULL &&
              strcmp(cfg.host_history[0].password, "pw-9") == 0 &&
              strcmp(cfg.host_history[1].host, "h8.example") == 0 &&
              cfg.host_history[1].port == 2208 &&
              cfg.host_history[1].auth_mode == PF_AUTH_KEY &&
              wcscmp(cfg.host_history[1].key_path, L"C:\\keys\\h") == 0 &&
              cfg.host_history[1].password == NULL,
          "host history credentials roundtrip per address");
    pf_config_free(&cfg);

    /* a host-only history file inherits current credentials for the current host */
    {
        FILE *f = _wfopen(g_ini, L"wb");

        if (f != NULL) {
            fputs("[frmMain]\r\nConfigVersion=2\r\n"
                  "SSHIp=192.0.2.20\r\nSSHPort=2022\r\n"
                  "SSHPriKey=C:\\keys\\cur\r\nAuthMode=key\r\n"
                  "HostHistory0=192.0.2.20\r\n"
                  "HostHistory1=other.example\r\n",
                  f);
            fclose(f);
        }
        pf_config_init(&cfg);
        check(pf_config_load(&cfg, g_ini) == 0 &&
                  cfg.host_history_count == 2,
              "host-only history file loads");
        check(strcmp(cfg.host_history[0].host, "192.0.2.20") == 0 &&
                  cfg.host_history[0].port == 2022 &&
                  cfg.host_history[0].auth_mode == PF_AUTH_KEY &&
                  wcscmp(cfg.host_history[0].key_path, L"C:\\keys\\cur") ==
                      0 &&
                  cfg.host_history[0].password == NULL,
              "matching legacy history entry inherits current credentials");
        check(strcmp(cfg.host_history[1].host, "other.example") == 0 &&
                  cfg.host_history[1].port == 22 &&
                  cfg.host_history[1].auth_mode == PF_AUTH_KEY &&
                  cfg.host_history[1].key_path[0] == L'\0' &&
                  cfg.host_history[1].password == NULL,
              "other legacy history entry keeps defaults");
        pf_config_free(&cfg);
    }

    /* rule editing */
    pf_config_init(&cfg);
    check(pf_config_add_rule(&cfg, PF_RULE_FORWARD, 9000, 90) == 0,
          "add forward rule");
    check(pf_config_add_rule(&cfg, PF_RULE_FORWARD, 0, 90) != 0,
          "forward rule needs remote port");
    check(pf_config_add_rule(&cfg, PF_RULE_SOCKS, 1234, 0) != 0,
          "socks rule needs local port");
    check(cfg.rule_count == 1, "rejected rules not added");
    check(pf_config_remove_rule(&cfg, 0) == 0 && cfg.rule_count == 0,
          "remove rule");
    check(pf_config_remove_rule(&cfg, 0) != 0, "remove out of range rejected");
    pf_config_free(&cfg);

    /* local->remote rules keep their direction and target through v2 files */
    remove_file();
    pf_config_init(&cfg);
    check(pf_config_add_rule_ex(&cfg, PF_RULE_LOCAL, 3306, 13306,
                                "db.internal") == 0,
          "add local->remote rule");
    check(pf_config_add_rule_ex(&cfg, PF_RULE_LOCAL, 0, 13307, "x") != 0,
          "local rule needs a target port");
    check(pf_config_add_rule_ex(&cfg, PF_RULE_LOCAL, 3306, 0, "x") != 0,
          "local rule needs a listen port");
    check(pf_config_add_rule(&cfg, PF_RULE_FORWARD, 2200, 22) == 0,
          "add remote->local rule next to it");
    check(pf_config_save(&cfg, g_ini) == 0, "save mixed directions");
    pf_config_free(&cfg);

    text = read_whole(g_ini);
    check(text != NULL && strstr(text, "ForwardMode0=local") != NULL &&
              strstr(text, "TargetHost0=db.internal") != NULL,
          "local direction is serialized");
    check(text != NULL && strstr(text, "ForwardMode1=") == NULL,
          "remote direction keeps its legacy file shape");
    free(text);

    pf_config_init(&cfg);
    check(pf_config_load(&cfg, g_ini) == 0, "reload mixed directions");
    check(cfg.rule_count == 2 && cfg.rules[0].kind == PF_RULE_LOCAL &&
              cfg.rules[0].remote_port == 3306 &&
              cfg.rules[0].local_port == 13306 &&
              strcmp(cfg.rules[0].target_host, "db.internal") == 0,
          "local rule roundtrip");
    check(cfg.rules[1].kind == PF_RULE_FORWARD &&
              cfg.rules[1].remote_port == 2200 && cfg.rules[1].local_port == 22,
          "remote rule unaffected by the local row");
    pf_config_free(&cfg);

    /* a hand-written local row without TargetHostN falls back to loopback */
    {
        FILE *f = _wfopen(g_ini, L"wb");

        if (f != NULL) {
            fputs("[frmMain]\r\nConfigVersion=2\r\n"
                  "RemotePort0=5432\r\nLocalPort0=15432\r\n"
                  "ForwardMode0=local\r\n"
                  "RemotePort1=2200\r\nLocalPort1=22\r\n",
                  f);
            fclose(f);
        }
        pf_config_init(&cfg);
        check(pf_config_load(&cfg, g_ini) == 0, "local-only file loads");
        check(cfg.rule_count == 2 && cfg.rules[0].kind == PF_RULE_LOCAL &&
                  strcmp(cfg.rules[0].target_host, "127.0.0.1") == 0,
              "missing TargetHostN defaults to 127.0.0.1");
        check(cfg.rules[1].kind == PF_RULE_FORWARD,
              "files without ForwardModeN stay remote->local");
        pf_config_free(&cfg);
    }

    /* a DPAPI blob from another machine/user must not become a password */
    {
        FILE *f = _wfopen(g_ini, L"wb");
        if (f != NULL) {
            fputs("[frmMain]\r\nConfigVersion=2\r\n"
                  "SSHPassEnc=Zm9vYmFy\r\n"
                  "SSHIp=192.0.2.11\r\nSSHPort=22\r\n",
                  f);
            fclose(f);
        }
        pf_config_init(&cfg);
        check(pf_config_load(&cfg, g_ini) == 0, "bad blob file loads");
        check(cfg.password == NULL && cfg.password_lost == 1,
              "unreadable blob reported, no password");
        check(strcmp(cfg.host, "192.0.2.11") == 0,
              "other settings still load");
        pf_config_free(&cfg);
    }

    /* every rule the table can hold survives a roundtrip */
    remove_file();
    pf_config_init(&cfg);
    for (i = 0; i < PF_CONFIG_MAX_RULES; i++)
        pf_config_add_rule(&cfg, PF_RULE_FORWARD,
                           (unsigned short)(10000 + i),
                           (unsigned short)(20000 + i));
    check(pf_config_save(&cfg, g_ini) == 0, "save full rule table");
    pf_config_free(&cfg);

    pf_config_init(&cfg);
    check(pf_config_load(&cfg, g_ini) == 0, "load full rule table");
    check(cfg.rule_count == PF_CONFIG_MAX_RULES, "all rules survive");
    check(cfg.rules[PF_CONFIG_MAX_RULES - 1].remote_port ==
              10000 + PF_CONFIG_MAX_RULES - 1,
          "last rule intact");
    /* Editing replaces a row in place without changing table size. */
    check(pf_config_set_rule(&cfg, 0, PF_RULE_LOCAL, 5432, 15432,
                              "localhost") == 0,
          "edit a row in a full table");
    check(cfg.rule_count == PF_CONFIG_MAX_RULES &&
              cfg.rules[0].kind == PF_RULE_LOCAL &&
              strcmp(cfg.rules[0].target_host, "localhost") == 0 &&
              cfg.rules[1].remote_port == 10001,
          "edit preserves row count and neighboring rows");
    check(pf_config_set_rule(&cfg, 0, PF_RULE_LOCAL, 0, 15432,
                              "localhost") != 0 &&
              cfg.rules[0].remote_port == 5432,
          "invalid edit leaves original row intact");
    check(pf_config_set_rule(&cfg, -1, PF_RULE_SOCKS, 0, 1080, NULL) != 0,
          "edit rejects invalid index");
    check(pf_config_save(&cfg, g_ini) == 0, "save edited rule");
    pf_config_free(&cfg);
    pf_config_init(&cfg);
    check(pf_config_load(&cfg, g_ini) == 0 &&
              cfg.rules[0].kind == PF_RULE_LOCAL &&
              cfg.rules[0].local_port == 15432 &&
              cfg.rules[0].remote_port == 5432,
          "edited rule survives reload");
    pf_config_free(&cfg);

    DeleteFileW(g_ini);
    RemoveDirectoryW(g_dir);

    if (failures) {
        printf("\n%d failure(s)\n", failures);
        return 1;
    }
    printf("\nall config tests passed\n");
    return 0;
}