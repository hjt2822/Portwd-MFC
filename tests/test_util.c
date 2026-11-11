#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

static int failures;

static void check(int cond, const char *what)
{
    if (cond) {
        printf("ok   %s\n", what);
    } else {
        printf("FAIL %s\n", what);
        failures++;
    }
}

int main(void)
{
    wchar_t wide[64];
    char utf8[128];
    wchar_t *wd;
    char *u8;
    char *dir;
    wchar_t path[MAX_PATH];

    check(pf_utf8_to_wide("\xE5\xAF\x86\xE7\xA0\x81" "abc", wide, 64) == 0,
          "utf8 -> wide");
    check(wcscmp(wide, L"\x5BC6\x7801" L"abc") == 0, "utf8 -> wide content");

    check(pf_wide_to_utf8(wide, utf8, sizeof(utf8)) == 0, "wide -> utf8");
    check(strcmp(utf8, "\xE5\xAF\x86\xE7\xA0\x81" "abc") == 0,
          "wide -> utf8 content");

    check(pf_utf8_to_wide("\xFF", wide, 64) != 0, "invalid utf8 rejected");
    check(pf_utf8_to_wide("x", wide, 1) != 0, "truncated buffer rejected");

    wd = pf_utf8_to_wide_dup("test");
    check(wd != NULL && wcscmp(wd, L"test") == 0, "utf8_to_wide_dup");
    free(wd);

    u8 = pf_wide_to_utf8_dup(L"test");
    check(u8 != NULL && strcmp(u8, "test") == 0, "wide_to_utf8_dup");
    free(u8);

    u8 = pf_acp_to_utf8_dup("plain-ascii");
    check(u8 != NULL && strcmp(u8, "plain-ascii") == 0, "acp_to_utf8_dup");
    free(u8);

    check(pf_exe_dir(path, MAX_PATH) == 0, "exe_dir");
    check(wcslen(path) > 0 && path[wcslen(path) - 1] != L'\\',
          "exe_dir has no trailing separator");

    check(pf_path_join(path, MAX_PATH, L"C:\\a", L"b") == 0 &&
              wcscmp(path, L"C:\\a\\b") == 0,
          "path_join plain");
    check(pf_path_join(path, MAX_PATH, L"C:\\a\\", L"b") == 0 &&
              wcscmp(path, L"C:\\a\\b") == 0,
          "path_join trailing separator");
    check(pf_path_join(path, 4, L"C:\\a", L"bbbb") != 0,
          "path_join truncation rejected");

    dir = pf_wide_to_utf8_dup(L"");
    check(dir != NULL && *dir == '\0', "empty wide -> empty utf8");
    free(dir);

    if (failures) {
        printf("\n%d failure(s)\n", failures);
        return 1;
    }
    printf("\nall util tests passed\n");
    return 0;
}