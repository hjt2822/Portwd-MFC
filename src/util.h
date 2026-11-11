#ifndef PF_UTIL_H
#define PF_UTIL_H

#include <stddef.h>
#include <wchar.h>

/* UTF-8 <-> UTF-16 helpers. Return 0 on success, -1 on error/truncation. */
int pf_utf8_to_wide(const char *src, wchar_t *dst, size_t dst_cch);
int pf_wide_to_utf8(const wchar_t *src, char *dst, size_t dst_cb);

/* Heap copies; caller frees. NULL on error. */
wchar_t *pf_utf8_to_wide_dup(const char *src);
char *pf_wide_to_utf8_dup(const wchar_t *src);

/* Legacy cfg files are ANSI (system code page); these convert at the edge. */
char *pf_acp_to_utf8_dup(const char *src);
char *pf_wide_to_acp_dup(const wchar_t *src);
char *pf_utf8_dup(const char *src);

/*
 * Reads a text file through Win32 (UTF-16 paths work) and returns its bytes
 * with a NUL terminator. Returns 0 on success; *out is heap and owned by the
 * caller. Missing files return -1.
 */
int pf_read_text_file(const wchar_t *path, char **out, size_t *out_len);

/* Directory of the running executable, without trailing separator. */
int pf_exe_dir(wchar_t *dst, size_t dst_cch);

/* dst = dir + separator + name. */
int pf_path_join(wchar_t *dst, size_t dst_cch, const wchar_t *dir, const wchar_t *name);

#endif /* PF_UTIL_H */