#include "util.h"

#include <windows.h>
#include <stdlib.h>
#include <string.h>

#define PF_CP_ACP 0
#define PF_CP_UTF8 65001

/* 功能：按指定代码页将字符串转换为 UTF-8，并返回由堆分配的副本。 */
static char *cp_to_utf8_dup(const char *src, UINT cp)
{
    wchar_t *wide;
    char *out;
    int wlen, olen;

    if (src == NULL)
        return NULL;

    wlen = MultiByteToWideChar(cp, 0, src, -1, NULL, 0);
    if (wlen <= 0)
        return NULL;
    wide = malloc((size_t)wlen * sizeof(wchar_t));
    if (wide == NULL)
        return NULL;
    if (MultiByteToWideChar(cp, 0, src, -1, wide, wlen) != wlen) {
        free(wide);
        return NULL;
    }

    olen = WideCharToMultiByte(CP_UTF8, 0, wide, wlen, NULL, 0, NULL, NULL);
    if (olen <= 0) {
        free(wide);
        return NULL;
    }
    out = malloc((size_t)olen);
    if (out != NULL && WideCharToMultiByte(CP_UTF8, 0, wide, wlen, out, olen,
                                           NULL, NULL) != olen) {
        free(out);
        out = NULL;
    }
    free(wide);
    return out;
}

/* 功能：将系统 ANSI 代码页字符串转换为 UTF-8，并返回堆分配的副本。 */
char *pf_acp_to_utf8_dup(const char *src)
{
    return cp_to_utf8_dup(src, PF_CP_ACP);
}

/* 功能：复制 UTF-8 字符串到堆内存，调用方负责释放。 */
char *pf_utf8_dup(const char *src)
{
    size_t n;
    char *out;

    if (src == NULL)
        return NULL;
    n = strlen(src) + 1;
    out = malloc(n);
    if (out != NULL)
        memcpy(out, src, n);
    return out;
}

/* 功能：将宽字符串转换为系统 ANSI 代码页，并返回堆分配的副本。 */
char *pf_wide_to_acp_dup(const wchar_t *src)
{
    char *out;
    int n;

    if (src == NULL)
        return NULL;
    n = WideCharToMultiByte(CP_ACP, 0, src, -1, NULL, 0, NULL, NULL);
    if (n <= 0)
        return NULL;
    out = malloc((size_t)n);
    if (out != NULL &&
        WideCharToMultiByte(CP_ACP, 0, src, -1, out, n, NULL, NULL) != n) {
        free(out);
        out = NULL;
    }
    return out;
}

/* 功能：通过 Win32 读取文本文件，将内容和长度返回给调用方。 */
int pf_read_text_file(const wchar_t *path, char **out, size_t *out_len)
{
    HANDLE h;
    LARGE_INTEGER size;
    DWORD got = 0;
    char *buf;

    if (path == NULL || out == NULL || out_len == NULL)
        return -1;
    *out = NULL;
    *out_len = 0;

    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return -1;
    if (!GetFileSizeEx(h, &size) || size.QuadPart < 0 ||
        size.QuadPart > 1024 * 1024) {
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

/* 功能：把 UTF-8 字符串转换为宽字符串并写入调用方缓冲区；非法编码或截断返回 -1。 */
int pf_utf8_to_wide(const char *src, wchar_t *dst, size_t dst_cch)
{
    int n;

    if (dst == NULL || dst_cch == 0 || dst_cch > 0x7FFFFFFF)
        return -1;
    if (src == NULL) {
        dst[0] = L'\0';
        return 0;
    }

    n = MultiByteToWideChar(PF_CP_UTF8, MB_ERR_INVALID_CHARS, src, -1, dst,
                            (int)dst_cch);
    return (n > 0) ? 0 : -1;
}

/* 功能：把宽字符串转换为 UTF-8 并写入调用方缓冲区；截断或失败返回 -1。 */
int pf_wide_to_utf8(const wchar_t *src, char *dst, size_t dst_cb)
{
    int n;

    if (dst == NULL || dst_cb == 0 || dst_cb > 0x7FFFFFFF)
        return -1;
    if (src == NULL) {
        dst[0] = '\0';
        return 0;
    }

    n = WideCharToMultiByte(CP_UTF8, 0, src, -1, dst, (int)dst_cb, NULL, NULL);
    return (n > 0) ? 0 : -1;
}

/* 功能：把 UTF-8 字符串转换为堆分配的宽字符串，调用方负责释放。 */
wchar_t *pf_utf8_to_wide_dup(const char *src)
{
    wchar_t *out;
    int n;

    if (src == NULL)
        return NULL;
    n = MultiByteToWideChar(PF_CP_UTF8, MB_ERR_INVALID_CHARS, src, -1, NULL, 0);
    if (n <= 0)
        return NULL;
    out = malloc((size_t)n * sizeof(wchar_t));
    if (out != NULL &&
        MultiByteToWideChar(PF_CP_UTF8, MB_ERR_INVALID_CHARS, src, -1, out,
                            n) != n) {
        free(out);
        out = NULL;
    }
    return out;
}

/* 功能：把宽字符串转换为堆分配的 UTF-8 字符串，调用方负责释放。 */
char *pf_wide_to_utf8_dup(const wchar_t *src)
{
    char *out;
    int n;

    if (src == NULL)
        return NULL;
    n = WideCharToMultiByte(CP_UTF8, 0, src, -1, NULL, 0, NULL, NULL);
    if (n <= 0)
        return NULL;
    out = malloc((size_t)n);
    if (out != NULL &&
        WideCharToMultiByte(CP_UTF8, 0, src, -1, out, n, NULL, NULL) != n) {
        free(out);
        out = NULL;
    }
    return out;
}

/* 功能：获取当前可执行文件所在目录（不含末尾分隔符），写入调用方缓冲区。 */
int pf_exe_dir(wchar_t *dst, size_t dst_cch)
{
    DWORD n;
    wchar_t *slash;

    if (dst == NULL || dst_cch == 0 || dst_cch > 0x7FFFFFFF)
        return -1;

    n = GetModuleFileNameW(NULL, dst, (DWORD)dst_cch);
    if (n == 0 || n >= dst_cch)
        return -1;

    slash = wcsrchr(dst, L'\\');
    if (slash == NULL)
        return -1;
    *slash = L'\0';
    return 0;
}

/* 功能：把目录和文件名拼接为完整路径（自动补分隔符），缓冲区不足返回 -1。 */
int pf_path_join(wchar_t *dst, size_t dst_cch, const wchar_t *dir,
                 const wchar_t *name)
{
    size_t dlen, nlen, need;

    if (dst == NULL || dst_cch == 0 || dir == NULL || name == NULL)
        return -1;

    dlen = wcslen(dir);
    nlen = wcslen(name);
    need = dlen + nlen + 2;
    if (need > dst_cch)
        return -1;

    memcpy(dst, dir, dlen * sizeof(wchar_t));
    if (dlen > 0 && dst[dlen - 1] != L'\\' && dst[dlen - 1] != L'/')
        dst[dlen++] = L'\\';
    memcpy(dst + dlen, name, (nlen + 1) * sizeof(wchar_t));
    return 0;
}