#include "log.h"

#include "util.h"

#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION g_lock;
static FILE *g_file = NULL;
static pf_log_sink g_sink = NULL;
static void *g_sink_ctx = NULL;
static pf_log_level g_min_level = PF_LOG_INFO;

/* 功能：INIT_ONCE 回调：初始化保护日志文件的临界区。 */
static BOOL CALLBACK init_lock(PINIT_ONCE once, PVOID param, PVOID *ctx)
{
    (void)once;
    (void)param;
    (void)ctx;
    InitializeCriticalSection(&g_lock);
    return TRUE;
}

/* 功能：确保临界区只初始化一次（线程安全地延迟初始化）。 */
static void ensure_lock(void)
{
    InitOnceExecuteOnce(&g_once, init_lock, NULL, NULL);
}

/* 功能：返回日志级别的短名称（DEBUG/INFO/WARN/ERROR）。 */
const char *pf_log_level_name(pf_log_level level)
{
    switch (level) {
    case PF_LOG_DEBUG: return "DEBUG";
    case PF_LOG_INFO:  return "INFO";
    case PF_LOG_WARN:  return "WARN";
    case PF_LOG_ERROR: return "ERROR";
    default:           return "?";
    }
}

/* 功能：日志文件超过大小上限时先删除旧备份，再把它重命名为 .1。 */
static void rotate_if_needed(const wchar_t *path)
{
    WIN32_FILE_ATTRIBUTE_DATA fad;
    wchar_t old_path[1024 + 8];

    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &fad))
        return;
    if (fad.nFileSizeHigh == 0 && fad.nFileSizeLow < PF_LOG_ROTATE_BYTES)
        return;
    if (wcslen(path) + 8 >= sizeof(old_path) / sizeof(old_path[0]))
        return;

    wcscpy(old_path, path);
    wcscat(old_path, L".1");
    DeleteFileW(old_path);
    MoveFileW(path, old_path);
}

/* 功能：按需轮转后以追加模式打开日志文件，新文件写入 UTF-8 BOM；成功返回 0。 */
int pf_log_open(const wchar_t *path)
{
    FILE *f;
    WIN32_FILE_ATTRIBUTE_DATA fad;
    int fresh;

    ensure_lock();
    if (path == NULL)
        return -1;

    rotate_if_needed(path);

    fresh = !GetFileAttributesExW(path, GetFileExInfoStandard, &fad) ||
            (fad.nFileSizeHigh == 0 && fad.nFileSizeLow == 0);

    f = _wfopen(path, L"ab");
    if (f == NULL)
        return -1;

    EnterCriticalSection(&g_lock);
    if (g_file != NULL)
        fclose(g_file);
    g_file = f;
    /* Publish the file and initialize its BOM under the same lock: concurrent
       writers must not precede the BOM, and close must not invalidate f. */
    if (fresh) {
        static const char bom[] = "\xEF\xBB\xBF";
        fwrite(bom, 1, sizeof(bom) - 1, f);
        fflush(f);
    }
    LeaveCriticalSection(&g_lock);
    return 0;
}

/* 功能：在程序所在目录打开默认日志文件 portfwd.log。 */
int pf_log_open_default(void)
{
    wchar_t dir[MAX_PATH];
    wchar_t path[1024];

    if (pf_exe_dir(dir, MAX_PATH) != 0)
        return -1;
    if (pf_path_join(path, 1024, dir, L"portfwd.log") != 0)
        return -1;
    return pf_log_open(path);
}

/* 功能：关闭当前日志文件（可在锁内安全地重复调用）。 */
void pf_log_close(void)
{
    ensure_lock();
    EnterCriticalSection(&g_lock);
    if (g_file != NULL) {
        fclose(g_file);
        g_file = NULL;
    }
    LeaveCriticalSection(&g_lock);
}

/* 功能：设置额外的日志回调（例如界面日志面板）及其上下文。 */
void pf_log_set_sink(pf_log_sink sink, void *ctx)
{
    ensure_lock();
    EnterCriticalSection(&g_lock);
    g_sink = sink;
    g_sink_ctx = ctx;
    LeaveCriticalSection(&g_lock);
}

/* 功能：设置最低输出级别，低于该级别的日志会被丢弃。 */
void pf_log_set_level(pf_log_level min_level)
{
    ensure_lock();
    EnterCriticalSection(&g_lock);
    g_min_level = min_level;
    LeaveCriticalSection(&g_lock);
}

/* 功能：格式化一条带时间戳和级别的日志，写入文件、调试输出并调用回调。 */
void pf_log_write(pf_log_level level, const char *fmt, ...)
{
    SYSTEMTIME st;
    char body[2048];
    char line[2200];
    pf_log_sink sink;
    void *sink_ctx;
    va_list ap;

    ensure_lock();

    EnterCriticalSection(&g_lock);
    if (level < g_min_level) {
        LeaveCriticalSection(&g_lock);
        return;
    }
    LeaveCriticalSection(&g_lock);

    va_start(ap, fmt);
    vsnprintf(body, sizeof(body), fmt, ap);
    va_end(ap);
    body[sizeof(body) - 1] = '\0';

    GetLocalTime(&st);
    snprintf(line, sizeof(line), "%04u-%02u-%02u %02u:%02u:%02u [%s] %s",
             (unsigned)st.wYear, (unsigned)st.wMonth, (unsigned)st.wDay,
             (unsigned)st.wHour, (unsigned)st.wMinute, (unsigned)st.wSecond,
             pf_log_level_name(level), body);

    EnterCriticalSection(&g_lock);
    if (g_file != NULL) {
        fprintf(g_file, "%s\r\n", line);
        fflush(g_file);
    }
    sink = g_sink;
    sink_ctx = g_sink_ctx;
    LeaveCriticalSection(&g_lock);

    OutputDebugStringA(line);
    OutputDebugStringA("\n");

    if (sink != NULL)
        sink(level, line, sink_ctx);
}