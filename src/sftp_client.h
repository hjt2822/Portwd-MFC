#ifndef PF_SFTP_CLIENT_H
#define PF_SFTP_CLIENT_H
#include "ssh_client.h"
#include <windows.h>
#define PF_SFTP_MAX_ENTRIES 2048
#define PF_SFTP_PATH 4096
typedef struct { char name[1024]; unsigned type; unsigned long long size; } pf_sftp_entry;
typedef struct {
    int connected, busy, overwrite;
    unsigned sequence;
    unsigned long long done, total;
    char path[PF_SFTP_PATH], detail[512];
    unsigned count;
    pf_sftp_entry entries[PF_SFTP_MAX_ENTRIES];
} pf_sftp_snapshot;
/* init/destroy outside all producers; start/stop on application control thread. */
void pf_sftp_initialize(void);
/* 功能：断开 SFTP 会话并释放模块级资源。 */
void pf_sftp_destroy(void);
/* 功能：使用给定 SSH 配置建立 SFTP 连接。 */
int pf_sftp_connect(const pf_ssh_options *options);
/* 功能：取消当前操作并断开 SFTP 连接。 */
void pf_sftp_disconnect(void);
/* 功能：获取当前完整的 SFTP 状态和目录快照。 */
void pf_sftp_get_snapshot(pf_sftp_snapshot *out);
/* out must contain a previous snapshot (zero initialization is sufficient).
   Always refresh status; copy directory entries only when sequence/count or
   connection state changed. force_entries requests an unconditional full copy.
   Returns 1 when entries were copied, otherwise 0. */
int pf_sftp_refresh_snapshot(pf_sftp_snapshot *out, int force_entries);
/* one pending operation, copied synchronously. kind: 1 list, 2 download, 3 upload */
int pf_sftp_request(int kind, const char *remote, const wchar_t *local);
/* 功能：请求取消正在进行或等待中的 SFTP 操作。 */
void pf_sftp_cancel(void);
/* 功能：提交远端文件覆盖确认结果。 */
void pf_sftp_confirm(int yes);
#endif
