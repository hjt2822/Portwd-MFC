#include "terminal_highlight.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
    return 1; \
} } while (0)

#define CAPACITY 256

static int ascii_cells(VTermScreenCell *cells, const char *text)
{
    int i, length = (int)strlen(text);
    memset(cells, 0, sizeof(*cells) * CAPACITY);
    for (i = 0; i < length; ++i) {
        cells[i].chars[0] = (unsigned char)text[i];
        cells[i].width = 1;
    }
    return length;
}

static int check_listing(const char *line, const char *name,
                         pf_highlight_role expected, int link)
{
    VTermScreenCell cells[CAPACITY], original[CAPACITY];
    pf_highlight_role roles[CAPACITY];
    int cols = ascii_cells(cells, line);
    int start = (int)(strstr(line, name) - line);
    int end = start + (int)strlen(name), i;
    memcpy(original, cells, sizeof(cells));
    for (i = 0; i < CAPACITY; ++i)
        roles[i] = PF_HL_COUNT;
    pf_highlight_line(cells, cols, roles);
    for (i = 0; i < cols; ++i)
        CHECK(roles[i] == (i >= start && i < end ? expected : PF_HL_NONE));
    CHECK(roles[cols] == PF_HL_COUNT);
    CHECK(memcmp(original, cells, sizeof(cells)) == 0);
    if (link)
        CHECK(strstr(line, " -> ") != NULL);
    return 0;
}

static int test_listings(void)
{
    static const struct {
        const char *line;
        const char *name;
        pf_highlight_role role;
    } cases[] = {
        {"drwxr-xr-x 2 alice staff 4096 Jan 12 09:45 my directory  ",
         "my directory", PF_HL_DIRECTORY},
        {"-rwxr-xr-x 1 root root 42 Dec 31 2025 run me",
         "run me", PF_HL_EXECUTABLE},
        {"-rw-r--r-- 1 bob users 1 Feb 1 01:02 ERROR notes",
         "ERROR notes", PF_HL_NONE},
        {"-rwsr----- 1 root root 42 Mar 2 2024 setuid",
         "setuid", PF_HL_EXECUTABLE},
        {"-rw---s--- 1 root root 42 Mar 2 2024 setgid",
         "setgid", PF_HL_EXECUTABLE},
        {"-rw------t 1 root root 42 Mar 2 2024 sticky",
         "sticky", PF_HL_EXECUTABLE},
        {"-rwSr-Sr-T 1 root root 42 Mar 2 2024 uppercase bits",
         "uppercase bits", PF_HL_NONE},
        {"drwSr-Sr-T 1 root root 42 Mar 2 2024 directory",
         "directory", PF_HL_DIRECTORY},
        {"prw------- 1 root root 0 Apr 3 2026 pipe",
         "pipe", PF_HL_NONE}
    };
    size_t i;
    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        CHECK(check_listing(cases[i].line, cases[i].name, cases[i].role, 0) == 0);
    CHECK(check_listing("lrwxrwxrwx 1 alice staff 11 May 9 12:01 my link -> ERROR target",
                        "my link", PF_HL_LINK, 1) == 0);
    CHECK(check_listing("lrwxrwxrwx 1 alice staff 11 May 9 12:01 link",
                        "link", PF_HL_LINK, 0) == 0);
    return 0;
}

static int test_no_inference(void)
{
    static const char *const lines[] = {
        "folder/ script.sh executable.exe file.txt",
        "my directory another directory",
        " drwxr-xr-x 2 alice staff 4096 Jan 12 09:45 name",
        "prefix drwxr-xr-x 2 alice staff 4096 Jan 12 09:45 name",
        "drwxr-xr-q 2 alice staff 4096 Jan 12 09:45 name",
        "drwxr-xr-xz 2 alice staff 4096 Jan 12 09:45 name",
        "drwxr-xr-x+ 2 alice staff 4096 Jan 12 09:45 name",
        "drwxr-xr-x two alice staff 4096 Jan 12 09:45 name",
        "drwxr-xr-x 2 alice staff large Jan 12 09:45 name",
        "drwxr-xr-x 2 alice staff 4096 Xxx 12 09:45 name",
        "drwxr-xr-x 2 alice staff 4096 Jan 32 09:45 name",
        "drwxr-xr-x 2 alice staff 4096 Jan 12 25:45 name",
        "drwxr-xr-x 2 alice staff 4096 Jan 12 09:60 name",
        "drwxr-xr-x 2 alice staff 4096 Jan 12 later name",
        "drwxr-xr-x 2 alice staff 4096 Jan 12 2026",
        "drwxr-xr-x 2 alice staff 4096 Jan 12",
        "drwxr-xr-x",
        "", "d"
    };
    VTermScreenCell cells[CAPACITY];
    pf_highlight_role roles[CAPACITY];
    size_t i;
    for (i = 0; i < sizeof(lines) / sizeof(lines[0]); ++i) {
        int col, cols = ascii_cells(cells, lines[i]);
        pf_highlight_line(cells, cols, roles);
        for (col = 0; col < cols; ++col)
            CHECK(roles[col] == PF_HL_NONE);
    }
    return 0;
}

static int test_keywords(void)
{
    static const struct {
        const char *word;
        pf_highlight_role role;
    } cases[] = {
        {"ERROR", PF_HL_ERROR}, {"fatal", PF_HL_ERROR},
        {"FaIlEd", PF_HL_ERROR}, {"WARN", PF_HL_WARNING},
        {"Warning", PF_HL_WARNING}, {"success", PF_HL_SUCCESS},
        {"oK", PF_HL_SUCCESS}, {"INFO", PF_HL_NONE}
    };
    const char *mixed = "[error]: WARN; success/ok (FAILED) FATAL warning";
    const char *false_words =
        "ERRORS FATALITY FAILEDness preWARN WARNINGLY SUCCESSFUL OKAY "
        "book error_code 1ERROR ERROR2 _OK OK_";
    VTermScreenCell cells[CAPACITY];
    pf_highlight_role roles[CAPACITY];
    size_t i;
    int col, cols;
    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        cols = ascii_cells(cells, cases[i].word);
        pf_highlight_line(cells, cols, roles);
        for (col = 0; col < cols; ++col)
            CHECK(roles[col] == cases[i].role);
    }
    cols = ascii_cells(cells, false_words);
    pf_highlight_line(cells, cols, roles);
    for (col = 0; col < cols; ++col)
        CHECK(roles[col] == PF_HL_NONE);
    cols = ascii_cells(cells, mixed);
    pf_highlight_line(cells, cols, roles);
    {
        const char *words[] = {"error", "WARN", "success", "ok", "FAILED", "FATAL", "warning"};
        pf_highlight_role expected[] = {PF_HL_ERROR, PF_HL_WARNING, PF_HL_SUCCESS,
            PF_HL_SUCCESS, PF_HL_ERROR, PF_HL_ERROR, PF_HL_WARNING};
        pf_highlight_role all[CAPACITY];
        memset(all, 0, sizeof(all));
        for (i = 0; i < sizeof(words) / sizeof(words[0]); ++i) {
            int start = (int)(strstr(mixed, words[i]) - mixed);
            int end = start + (int)strlen(words[i]);
            for (col = start; col < end; ++col)
                all[col] = expected[i];
        }
        for (col = 0; col < cols; ++col)
            CHECK(roles[col] == all[col]);
    }
    return 0;
}

static int test_unicode_columns(void)
{
    VTermScreenCell cells[CAPACITY], original[CAPACITY];
    pf_highlight_role roles[CAPACITY];
    int start = ascii_cells(cells, "drwxr-xr-x 2 user group 0 Jan 1 2026 ");
    int cols = start + 5, i;
    /* UTF-8 filename "中 é": libvterm stores codepoints, not UTF-8 bytes. */
    cells[start].chars[0] = 0x4e2d;
    cells[start].width = 2;
    cells[start + 1].chars[0] = UINT32_MAX;
    cells[start + 2].chars[0] = ' ';
    cells[start + 2].width = 1;
    cells[start + 3].chars[0] = 'e';
    cells[start + 3].chars[1] = 0x301;
    cells[start + 3].width = 1;
    /* Last empty terminal cell is padding, not part of the filename. */
    memcpy(original, cells, sizeof(cells));
    pf_highlight_line(cells, cols, roles);
    for (i = 0; i < cols; ++i)
        CHECK(roles[i] == (i >= start && i < start + 4 ? PF_HL_DIRECTORY : PF_HL_NONE));
    CHECK(memcmp(cells, original, sizeof(cells)) == 0);
    cells[start + 1].chars[0] = 0;
    pf_highlight_line(cells, cols, roles);
    CHECK(roles[start + 1] == PF_HL_DIRECTORY);

    /* A wide UTF-8 glyph before a log token must not shift token columns. */
    ascii_cells(cells, "xx ERROR!");
    cells[0].chars[0] = 0x4e2d;
    cells[0].width = 2;
    cells[1].chars[0] = UINT32_MAX;
    pf_highlight_line(cells, 9, roles);
    for (i = 0; i < 9; ++i)
        CHECK(roles[i] == (i >= 3 && i < 8 ? PF_HL_ERROR : PF_HL_NONE));
    /* Unicode adjacency and combining marks do not form standalone keywords. */
    ascii_cells(cells, "xERROR");
    cells[0].chars[0] = 0xe9;
    pf_highlight_line(cells, 6, roles);
    for (i = 0; i < 6; ++i)
        CHECK(roles[i] == PF_HL_NONE);
    ascii_cells(cells, "ERROR");
    cells[4].chars[1] = 0x301;
    pf_highlight_line(cells, 5, roles);
    for (i = 0; i < 5; ++i)
        CHECK(roles[i] == PF_HL_NONE);
    return 0;
}

static int test_null_and_bounds(void)
{
    VTermScreenCell cells[CAPACITY];
    pf_highlight_role guarded[7];
    int i;
    ascii_cells(cells, "ERROR!");
    for (i = 0; i < 7; ++i)
        guarded[i] = PF_HL_COUNT;
    pf_highlight_line(NULL, 5, guarded + 1);
    CHECK(guarded[0] == PF_HL_COUNT && guarded[6] == PF_HL_COUNT);
    for (i = 1; i <= 5; ++i)
        CHECK(guarded[i] == PF_HL_NONE);
    pf_highlight_line(cells, 0, guarded);
    pf_highlight_line(cells, -1, guarded);
    CHECK(guarded[0] == PF_HL_COUNT);
    pf_highlight_line(cells, 5, NULL);
    pf_highlight_line(NULL, 0, NULL);
    pf_highlight_line(cells, 5, guarded + 1);
    CHECK(guarded[0] == PF_HL_COUNT && guarded[6] == PF_HL_COUNT);
    for (i = 1; i <= 5; ++i)
        CHECK(guarded[i] == PF_HL_ERROR);
    /* Only supplied columns participate, even when backing storage has more. */
    pf_highlight_line(cells, 4, guarded + 1);
    for (i = 1; i <= 4; ++i)
        CHECK(guarded[i] == PF_HL_NONE);
    cells[0].chars[0] = 0x4e2d;
    cells[0].width = 2;
    pf_highlight_line(cells, 1, guarded + 1);
    CHECK(guarded[1] == PF_HL_NONE);
    return 0;
}

int main(void)
{
    CHECK(test_listings() == 0);
    CHECK(test_no_inference() == 0);
    CHECK(test_keywords() == 0);
    CHECK(test_unicode_columns() == 0);
    CHECK(test_null_and_bounds() == 0);
    puts("terminal highlight tests passed");
    return 0;
}
