/*
 * Loads a cfg.ini and prints what the application would see. Used to verify
 * migration against a real legacy file; never prints the password itself.
 *
 * usage: inspect_config [cfg.ini] [--save-as out.ini]
 */
#include "config.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

/* argv is ANSI on a Windows console; the rest of the code speaks UTF-8. */
static int path_from_arg(const char *arg, wchar_t *dst, size_t cch)
{
    char *utf8 = pf_acp_to_utf8_dup(arg);
    int rc;

    if (utf8 == NULL)
        return -1;
    rc = pf_utf8_to_wide(utf8, dst, cch);
    free(utf8);
    return rc;
}

int main(int argc, char **argv)
{
    pf_config cfg;
    wchar_t path[1024];
    const char *save_as = NULL;
    char *key_utf8;
    int i;

    SetConsoleOutputCP(CP_UTF8);

    if (argc > 1 && strcmp(argv[1], "--save-as") != 0) {
        if (path_from_arg(argv[1], path, 1024) != 0) {
            fprintf(stderr, "bad path: %s\n", argv[1]);
            return 2;
        }
    } else if (pf_config_default_path(path, 1024) != 0) {
        fprintf(stderr, "cannot locate cfg.ini\n");
        return 2;
    }
    if (argc > 2 && strcmp(argv[1], "--save-as") == 0)
        save_as = argv[2];
    else if (argc > 3 && strcmp(argv[2], "--save-as") == 0)
        save_as = argv[3];

    pf_config_init(&cfg);
    if (pf_config_load(&cfg, path) != 0) {
        fprintf(stderr, "load failed\n");
        return 1;
    }

    printf("host=%s port=%u user=%s\n", cfg.host, (unsigned)cfg.port, cfg.user);
    printf("password=%s%s\n", cfg.password ? "(set)" : "(none)",
           cfg.password_lost ? " (unreadable DPAPI blob)" : "");
    key_utf8 = pf_wide_to_utf8_dup(cfg.key_path);
    printf("key_path=%s\n", key_utf8 != NULL ? key_utf8 : "");
    free(key_utf8);
    printf("socks_bind=%s start_minimized=%d autostart=%d\n", cfg.socks_bind,
           cfg.start_minimized, cfg.autostart);
    printf("legacy=%d needs_save=%d rules=%d\n", cfg.loaded_from_legacy,
           cfg.password_needs_save, cfg.rule_count);
    for (i = 0; i < cfg.rule_count; i++) {
        const pf_rule *r = &cfg.rules[i];
        if (r->kind == PF_RULE_SOCKS)
            printf("  rule %d: socks on %u\n", i, (unsigned)r->local_port);
        else
            printf("  rule %d: remote %u -> local %u\n", i,
                   (unsigned)r->remote_port, (unsigned)r->local_port);
    }

    if (save_as != NULL) {
        wchar_t out[1024];
        if (path_from_arg(save_as, out, 1024) != 0 ||
            pf_config_save(&cfg, out) != 0) {
            fprintf(stderr, "save failed\n");
            pf_config_free(&cfg);
            return 1;
        }
        printf("saved migrated copy to %s\n", save_as);
    }

    pf_config_free(&cfg);
    return 0;
}