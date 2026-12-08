#ifndef PF_LOG_H
#define PF_LOG_H

#include <wchar.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Thread-safe file log. Every line is written immediately so a crash or a
 * forced exit does not lose the tail. The file rotates once at startup when
 * it exceeds PF_LOG_ROTATE_BYTES.
 *
 * Lines are UTF-8 and never contain passwords, keys or forwarded bytes;
 * callers are responsible for not passing secrets to pf_log_write.
 */

#define PF_LOG_ROTATE_BYTES (4u * 1024u * 1024u)

typedef enum {
    PF_LOG_DEBUG = 0,
    PF_LOG_INFO  = 1,
    PF_LOG_WARN  = 2,
    PF_LOG_ERROR = 3
} pf_log_level;

/* Called with a complete line (without newline) on the logging thread. */
typedef void (*pf_log_sink)(pf_log_level level, const char *utf8_line,
                            void *ctx);

/* Opens path for append. Returns 0 on success. */
int pf_log_open(const wchar_t *path);

/* Defaults to exe_dir\portfwd.log. */
int pf_log_open_default(void);

/* 功能：关闭日志文件。 */
void pf_log_close(void);

/* 功能：设置额外的日志回调及上下文。 */
void pf_log_set_sink(pf_log_sink sink, void *ctx);
/* 功能：设置最低输出级别。 */
void pf_log_set_level(pf_log_level min_level);

/* 功能：写入一条日志（printf 风格格式串）。 */
void pf_log_write(pf_log_level level, const char *fmt, ...);

/* 功能：返回日志级别的文本名称。 */
const char *pf_log_level_name(pf_log_level level);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* PF_LOG_H */
