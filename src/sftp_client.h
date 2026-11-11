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
void pf_sftp_destroy(void);
int pf_sftp_connect(const pf_ssh_options *options);
void pf_sftp_disconnect(void);
void pf_sftp_get_snapshot(pf_sftp_snapshot *out);
/* one pending operation, copied synchronously. kind: 1 list, 2 download, 3 upload */
int pf_sftp_request(int kind, const char *remote, const wchar_t *local);
void pf_sftp_cancel(void);
void pf_sftp_confirm(int yes);
#endif
