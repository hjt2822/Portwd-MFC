#include "log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

static int failures;
static int sink_calls;
static char sink_last[256];
static pf_log_level sink_level;

static void check(int cond, const char *what)
{
    if (cond) {
        printf("ok   %s\n", what);
    } else {
        printf("FAIL %s\n", what);
        failures++;
    }
}

static void sink(pf_log_level level, const char *line, void *ctx)
{
    (void)ctx;
    sink_calls++;
    sink_level = level;
    snprintf(sink_last, sizeof(sink_last), "%s", line);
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

static void make_temp_dir(wchar_t *dir, size_t cch)
{
    wchar_t pid[24];

    GetTempPathW((DWORD)cch, dir);
    wcscat(dir, L"pf_log_");
    append_uint(pid, (unsigned long)GetCurrentProcessId());
    wcscat(dir, pid);
    CreateDirectoryW(dir, NULL);
}

static char *read_whole(const wchar_t *path, long *out_len)
{
    FILE *f = _wfopen(path, L"rb");
    long n;
    char *buf;

    *out_len = 0;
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
    if (buf != NULL) {
        buf[n] = '\0';
        *out_len = n;
    }
    fclose(f);
    return buf;
}

int main(void)
{
    wchar_t dir[MAX_PATH];
    wchar_t path[MAX_PATH];
    wchar_t rotated[MAX_PATH];
    char *text;
    long len;

    make_temp_dir(dir, MAX_PATH);
    wcscpy(path, dir);
    wcscat(path, L"\\test.log");
    wcscpy(rotated, path);
    wcscat(rotated, L".1");

    DeleteFileW(path);
    DeleteFileW(rotated);

    check(pf_log_open(path) == 0, "open log");
    pf_log_set_sink(sink, NULL);
    pf_log_set_level(PF_LOG_DEBUG);

    pf_log_write(PF_LOG_DEBUG, "debug %d", 1);
    pf_log_write(PF_LOG_ERROR, "boom %s", "now");

    check(sink_calls == 2, "sink called for both lines");
    check(sink_level == PF_LOG_ERROR, "sink gets the level");
    check(strstr(sink_last, "[ERROR] boom now") != NULL,
          "sink gets formatted line");

    pf_log_set_level(PF_LOG_WARN);
    pf_log_write(PF_LOG_INFO, "hidden");
    check(sink_calls == 2, "level filter suppresses info");

    pf_log_close();

    text = read_whole(path, &len);
    check(text != NULL && len > 3, "log file written");
    if (text != NULL) {
        check((unsigned char)text[0] == 0xEF &&
                  (unsigned char)text[1] == 0xBB &&
                  (unsigned char)text[2] == 0xBF,
              "file starts with UTF-8 BOM");
        check(strstr(text, "[DEBUG] debug 1") != NULL, "debug line persisted");
        check(strstr(text, "[ERROR] boom now") != NULL, "error line persisted");
        check(strstr(text, "hidden") == NULL, "filtered line absent");
        free(text);
    }

    /* rotation happens on open, before writing */
    pf_log_set_level(PF_LOG_INFO);
    {
        FILE *f = _wfopen(path, L"wb");
        char chunk[4096];
        memset(chunk, 'x', sizeof(chunk));
        if (f != NULL) {
            for (int i = 0; i < 1100; i++)
                fwrite(chunk, 1, sizeof(chunk), f);
            fclose(f);
        }
    }
    check(pf_log_open(path) == 0, "reopen with oversized log");
    check(GetFileAttributesW(rotated) != INVALID_FILE_ATTRIBUTES,
          "oversized log rotated to .1");
    pf_log_write(PF_LOG_INFO, "after rotation");
    pf_log_close();

    text = read_whole(path, &len);
    check(text != NULL && strstr(text, "after rotation") != NULL,
          "new log keeps writing after rotation");
    free(text);

    pf_log_set_sink(NULL, NULL);
    DeleteFileW(path);
    DeleteFileW(rotated);
    RemoveDirectoryW(dir);

    if (failures) {
        printf("\n%d failure(s)\n", failures);
        return 1;
    }
    printf("\nall log tests passed\n");
    return 0;
}