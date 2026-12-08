#include "sftp_client.h"
#include <libssh/sftp.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static CRITICAL_SECTION lock;
static pf_ssh *client;
static pf_sftp_snapshot view;
static HANDLE wake;
static volatile LONG cancelled, answer;
static int pending;
static char request_path[PF_SFTP_PATH];
static wchar_t request_local[32768];
/* 功能：检查停止事件及全局取消标志，判断 SFTP 操作是否应停止。 */
static int stopped(HANDLE stop) { return WaitForSingleObject(stop, 0) == WAIT_OBJECT_0 || InterlockedCompareExchange(&cancelled,0,0); }
/* 功能：在线程锁保护下更新界面状态详情文本。 */
static void notice(const char *text) { EnterCriticalSection(&lock); snprintf(view.detail,sizeof(view.detail),"%s",text); LeaveCriticalSection(&lock); }
/* 功能：在线程锁保护下更新文件传输的已完成量和总量。 */
static void progress(unsigned long long done, unsigned long long total) { EnterCriticalSection(&lock); view.done=done; view.total=total; LeaveCriticalSection(&lock); }
/* 功能：提示用户确认覆盖远端文件，并等待确认或取消；仅肯定答复返回真。 */
static int confirm(HANDLE stop) {
    InterlockedExchange(&answer,0);
    EnterCriticalSection(&lock); view.overwrite=1; LeaveCriticalSection(&lock);
    while (!stopped(stop) && !InterlockedCompareExchange(&answer,0,0)) WaitForSingleObject(wake,50);
    EnterCriticalSection(&lock); view.overwrite=0; LeaveCriticalSection(&lock);
    return !stopped(stop) && InterlockedCompareExchange(&answer,0,0)==1;
}
/* 功能：读取远端目录并将至多 PF_SFTP_MAX_ENTRIES 项写入共享快照。 */
static int list(sftp_session s, HANDLE stop, const char *path) {
    char *canonical=sftp_canonicalize_path(s,path);
    sftp_dir dir;
    pf_sftp_entry *rows;
    unsigned count=0;
    int rc=-1, limited=0;
    if (!canonical) return -1;
    if (strlen(canonical)>=PF_SFTP_PATH) { ssh_string_free_char(canonical); return -1; }
    dir=sftp_opendir(s,canonical);
    if (!dir) { ssh_string_free_char(canonical); return -1; }
    rows=calloc(PF_SFTP_MAX_ENTRIES,sizeof(*rows));
    if (!rows) goto end;
    while (!stopped(stop)) {
        sftp_attributes a=sftp_readdir(s,dir);
        if (!a) { if (sftp_dir_eof(dir)) rc=0; break; }
        if (strcmp(a->name,".") && strcmp(a->name,"..")) {
            if (count==PF_SFTP_MAX_ENTRIES) { limited=1; sftp_attributes_free(a); rc=0; break; }
            if (strlen(a->name)>=sizeof(rows[0].name)) { sftp_attributes_free(a); goto end; }
            strcpy(rows[count].name,a->name); rows[count].size=a->size; rows[count++].type=a->type;
        }
        sftp_attributes_free(a);
    }
    if (!rc && !stopped(stop)) {
        EnterCriticalSection(&lock);
        strcpy(view.path,canonical); view.count=count; memcpy(view.entries,rows,count*sizeof(*rows)); view.sequence++;
        LeaveCriticalSection(&lock);
        notice(limited ? "目录仅显示前 2048 项" : "目录已刷新");
    }
end:
    free(rows); sftp_closedir(dir); ssh_string_free_char(canonical); return rc;
}
/* 功能：在本地与远端之间上传或下载普通文件，报告传输进度并响应取消；
   下载先写临时文件再替换目标，上传覆盖既有文件前需用户确认。 */
static int transfer(sftp_session s,HANDLE stop,int upload,const char *remote,const wchar_t *local) {
    HANDLE disk=INVALID_HANDLE_VALUE;
    sftp_file file=NULL;
    sftp_attributes attr=NULL;
    wchar_t temp[32768];
    char buffer[32768];
    unsigned long long done=0,total=0;
    int rc=-1, temp_created=0;
    DWORD n;
    temp[0]=0;
    if (upload) {
        LARGE_INTEGER size;
        disk=CreateFileW(local,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
        if (disk==INVALID_HANDLE_VALUE || !GetFileSizeEx(disk,&size)) goto end;
        total=(unsigned long long)size.QuadPart;
        attr=sftp_lstat(s,remote);
        if (attr) {
            if (attr->type!=SSH_FILEXFER_TYPE_REGULAR || !confirm(stop)) goto end;
        } else if (sftp_get_error(s)!=SSH_FX_NO_SUCH_FILE) goto end;
        if (stopped(stop)) goto end;
        /* EXCL prevents a new remote file from being overwritten without consent. */
        file=sftp_open(s,remote,O_WRONLY|O_CREAT|(attr ? O_TRUNC : O_EXCL),0600);
        if (!file) goto end;
        if (!attr) {
            /* Raw SFTP permissions avoid Windows mode_t/CRT bit translation.
               Only new files get the default; overwrites retain their mode. */
            struct sftp_attributes_struct permissions={0};
            permissions.flags=SSH_FILEXFER_ATTR_PERMISSIONS;
            permissions.permissions=0644;
            if (sftp_setstat(s,remote,&permissions)!=SSH_OK) goto end;
        }
    } else {
        attr=sftp_stat(s,remote);
        if (!attr || attr->type!=SSH_FILEXFER_TYPE_REGULAR) goto end;
        total=attr->size;
        file=sftp_open(s,remote,O_RDONLY,0);
        if (!file) goto end;
        if (wcslen(local)>32000) goto end;
        for (unsigned i=0;i<100;i++) {
            swprintf(temp,32768,L"%ls.pf-%lu-%lu-%u.tmp",local,GetCurrentProcessId(),GetTickCount(),i);
            disk=CreateFileW(temp,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
            if (disk!=INVALID_HANDLE_VALUE) { temp_created=1; break; }
            if (GetLastError()!=ERROR_FILE_EXISTS && GetLastError()!=ERROR_ALREADY_EXISTS) goto end;
        }
    }
    if (!file || disk==INVALID_HANDLE_VALUE) goto end;
    progress(0,total);
    while (!stopped(stop)) {
        if (upload) {
            size_t off=0;
            if (!ReadFile(disk,buffer,sizeof(buffer),&n,NULL)) goto end;
            if (!n) { rc=0; break; }
            while (off<n && !stopped(stop)) {
                ssize_t written=sftp_write(file,buffer+off,n-off);
                if (written<=0) goto end;
                off+=(size_t)written; done+=(unsigned long long)written;
            }
        } else {
            ssize_t got=sftp_read(file,buffer,sizeof(buffer));
            size_t off=0;
            if (got<0) goto end;
            if (!got) { rc=0; break; }
            while (off<(size_t)got && !stopped(stop)) {
                if (!WriteFile(disk,buffer+off,(DWORD)((size_t)got-off),&n,NULL) || !n) goto end;
                off+=n; done+=n;
            }
        }
        progress(done,total);
    }
    if (stopped(stop) || (!upload && !rc && done!=total)) rc=-1;
    if (sftp_close(file)!=SSH_OK) rc=-1;
    file=NULL;
    if (!upload && !rc && !FlushFileBuffers(disk)) rc=-1;
    CloseHandle(disk); disk=INVALID_HANDLE_VALUE;
    if (!upload && !rc) {
        if (!MoveFileExW(temp,local,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) rc=-1;
        else temp_created=0;
    }
end:
    if (file) sftp_close(file);
    if (attr) sftp_attributes_free(attr);
    if (disk!=INVALID_HANDLE_VALUE) CloseHandle(disk);
    if (temp_created) DeleteFileW(temp);
    return rc;
}
/* 功能：作为 SSH 独占服务运行 SFTP 子系统，处理目录与文件操作请求直至停止或断线。 */
static void service(ssh_session session,void *stop_event,void *ctx) {
    HANDLE stop=(HANDLE)stop_event;
    sftp_session s;
    long timeout=3;
    (void)ctx;
    /* This session is exclusively owned by this service. Blocking SFTP calls
       have a finite transport timeout; cancellation is checked per 32 KiB. */
    ssh_options_set(session,SSH_OPTIONS_TIMEOUT,&timeout);
    ssh_set_blocking(session,1);
    s=sftp_new(session);
    if (!s || sftp_init(s)!=SSH_OK) { notice("SFTP 子系统启动失败，请断开后重连"); if(s) sftp_free(s); return; }
    EnterCriticalSection(&lock); view.connected=1; view.busy=1; LeaveCriticalSection(&lock);
    if (list(s,stop,".")!=0) notice("读取初始目录失败，可输入路径后刷新");
    EnterCriticalSection(&lock); view.busy=0; LeaveCriticalSection(&lock);
    while (WaitForSingleObject(stop,0)!=WAIT_OBJECT_0 && ssh_is_connected(session)) {
        int kind;
        char remote[PF_SFTP_PATH];
        wchar_t local[32768];
        EnterCriticalSection(&lock);
        kind=pending;
        if (kind) { pending=0; strcpy(remote,request_path); wcscpy(local,request_local); }
        LeaveCriticalSection(&lock);
        if (!kind) { WaitForSingleObject(wake,50); continue; }
        if (kind==1) {
            if(list(s,stop,remote)!=0) notice(stopped(stop)?"操作已取消":"目录读取失败");
        } else {
            int rc=transfer(s,stop,kind==3,remote,local);
            notice(rc==0 ? "传输完成" : stopped(stop) ? "传输已取消；上传可能保留部分远程文件" : "传输失败或拒绝覆盖；上传可能保留部分远程文件");
        }
        EnterCriticalSection(&lock); view.busy=0; view.overwrite=0; LeaveCriticalSection(&lock);
    }
    sftp_free(s);
    EnterCriticalSection(&lock); view.connected=0; view.busy=0; LeaveCriticalSection(&lock);
}
/* 功能：将 SSH 连接状态变化写入 SFTP 界面详情。 */
static void connection_state(pf_ssh_state state,const char *detail,void *ctx) {
    (void)ctx;
    if(state==PF_SSH_CONNECTING || state==PF_SSH_AUTHENTICATING || state==PF_SSH_RETRYING || state==PF_SSH_FATAL) notice(detail);
}
/* 功能：初始化 SFTP 全局临界区和操作唤醒事件。 */
void pf_sftp_initialize(void) { InitializeCriticalSection(&lock); wake=CreateEventW(NULL,FALSE,FALSE,NULL); }
/* 功能：断开 SFTP 会话并释放唤醒事件和全局临界区。 */
void pf_sftp_destroy(void) { pf_sftp_disconnect(); CloseHandle(wake); DeleteCriticalSection(&lock); }
/* 功能：重置 SFTP 视图状态并启动带独占服务回调的 SSH 连接。 */
int pf_sftp_connect(const pf_ssh_options *opt) {
    pf_ssh_callbacks cb={0};
    if(client) return -1;
    EnterCriticalSection(&lock);
    {
        unsigned next_sequence=view.sequence+1;
        memset(&view,0,sizeof(view));
        view.sequence=next_sequence;
    }
    snprintf(view.detail,sizeof(view.detail),"SFTP 连接中…");
    LeaveCriticalSection(&lock);
    InterlockedExchange(&cancelled,0); cb.run_service=service; cb.on_state=connection_state;
    return pf_ssh_start(&client,opt,&cb,NULL);
}
/* 功能：取消当前 SFTP 操作、停止 SSH 客户端并重置共享界面状态。 */
void pf_sftp_disconnect(void) {
    pf_sftp_cancel(); if(client) { pf_ssh_stop(client); client=NULL; }
    EnterCriticalSection(&lock); pending=0; view.connected=0; view.busy=0; view.overwrite=0; view.count=0; view.path[0]=0; view.sequence++; strcpy(view.detail,"SFTP 已断开"); LeaveCriticalSection(&lock);
}
/* 功能：在线程锁保护下复制当前完整 SFTP 状态快照。 */
void pf_sftp_get_snapshot(pf_sftp_snapshot *out) {
    EnterCriticalSection(&lock); *out=view; LeaveCriticalSection(&lock);
}
/* 功能：按序号、计数、连接状态或强制标志决定是否复制目录项，并始终刷新状态字段。 */
int pf_sftp_refresh_snapshot(pf_sftp_snapshot *out, int force_entries) {
    int changed;
    EnterCriticalSection(&lock);
    changed=force_entries || out->sequence!=view.sequence ||
        out->connected!=view.connected || out->count!=view.count;
    if (changed) *out=view;
    else memcpy(out,&view,offsetof(pf_sftp_snapshot,entries));
    LeaveCriticalSection(&lock);
    return changed;
}
/* 功能：校验并排队一个目录读取、下载或上传请求，复制其路径参数后唤醒服务线程。 */
int pf_sftp_request(int kind,const char *remote,const wchar_t *local) {
    int rc=-1;
    if(kind<1 || kind>3 || !remote || !remote[0] || strlen(remote)>=PF_SFTP_PATH || (kind>1 && (!local || wcslen(local)>=32768))) return -1;
    EnterCriticalSection(&lock);
    if(view.connected && !view.busy) {
        strcpy(request_path,remote); if(local) wcscpy(request_local,local); else request_local[0]=0;
        InterlockedExchange(&cancelled,0); view.busy=1; view.done=view.total=0; pending=kind; rc=0;
        strcpy(view.detail,kind==1?"正在读取目录…":"正在传输…");
    }
    LeaveCriticalSection(&lock); if(!rc) SetEvent(wake); return rc;
}
/* 功能：设置全局取消标志并唤醒等待中的 SFTP 服务线程。 */
void pf_sftp_cancel(void) { InterlockedExchange(&cancelled,1); SetEvent(wake); }
/* 功能：提交覆盖确认结果并唤醒等待确认的 SFTP 操作。 */
void pf_sftp_confirm(int yes) { InterlockedExchange(&answer,yes?1:2); SetEvent(wake); }
