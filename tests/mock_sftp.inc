/* Fixed in-memory SFTP v3 fixture. No server-provided path touches disk. */
#define WITH_SERVER 1
#include <libssh/sftp.h>
static void mock_sftp(ssh_session session,ssh_channel channel,volatile LONG *stopping,
                      volatile LONG *pause_read,volatile LONG *read_paused)
{
    sftp_session s;
    unsigned char *data=calloc(1,2*1024*1024);
    size_t length=5;
    int listed=0;
    long timeout=1;
    memcpy(data,"hello",5);
    ssh_set_blocking(session,1); ssh_options_set(session,SSH_OPTIONS_TIMEOUT,&timeout);
    s=sftp_server_new(session,channel);
    if(!s || sftp_server_init(s)!=SSH_OK) goto end;
    while(!*stopping && ssh_is_connected(session)) {
        sftp_client_message m=sftp_get_client_message(s);
        struct sftp_attributes_struct attr={0};
        const char *path;
        if(!m) break;
        path=m->filename?m->filename:"";
        attr.flags=SSH_FILEXFER_ATTR_SIZE|SSH_FILEXFER_ATTR_PERMISSIONS;
        attr.size=length; attr.permissions=0100600; attr.type=SSH_FILEXFER_TYPE_REGULAR;
        switch(m->type) {
        case SSH_FXP_REALPATH: sftp_reply_name(m,"/",NULL); break;
        case SSH_FXP_OPENDIR:
        case SSH_FXP_OPEN: {
            ssh_string h=ssh_string_from_char(m->type==SSH_FXP_OPENDIR?"dir":"file");
            if(!strcmp(path,"/missing") || !strcmp(path,"/denied")) sftp_reply_status(m,SSH_FX_PERMISSION_DENIED,"fixture denial");
            else { if(m->type==SSH_FXP_OPENDIR) listed=0; else if(m->flags&SSH_FXF_TRUNC) length=0; sftp_reply_handle(m,h); }
            ssh_string_free(h); break;
        }
        case SSH_FXP_READDIR:
            if(listed++) sftp_reply_status(m,SSH_FX_EOF,"end");
            else { sftp_reply_names_add(m,"sample.bin","sample.bin",&attr); attr.type=SSH_FILEXFER_TYPE_DIRECTORY; attr.permissions=0040700; sftp_reply_names_add(m,"folder","folder",&attr); sftp_reply_names(m); }
            break;
        case SSH_FXP_STAT: case SSH_FXP_LSTAT: case SSH_FXP_FSTAT:
            if(!strcmp(path,"/new.bin")) sftp_reply_status(m,SSH_FX_NO_SUCH_FILE,"new"); else sftp_reply_attr(m,&attr);
            break;
        case SSH_FXP_READ:
            if(InterlockedCompareExchange(pause_read,0,0)) {
                DWORD start=GetTickCount();
                InterlockedExchange(read_paused,1);
                while(InterlockedCompareExchange(pause_read,0,0) &&
                      !InterlockedCompareExchange(stopping,0,0) &&
                      GetTickCount()-start<5000) Sleep(1);
                InterlockedExchange(read_paused,0);
            }
            if(m->offset>=length) sftp_reply_status(m,SSH_FX_EOF,"end");
            else { size_t n=length-(size_t)m->offset; if(n>m->len)n=m->len; if(n>777)n=777; Sleep(2); sftp_reply_data(m,data+(size_t)m->offset,(int)n); }
            break;
        case SSH_FXP_WRITE: {
            size_t n=ssh_string_len(m->data);
            if(m->offset>2*1024*1024 || n>2*1024*1024-(size_t)m->offset) sftp_reply_status(m,SSH_FX_FAILURE,"fixture bound");
            else { Sleep(2); memcpy(data+(size_t)m->offset,ssh_string_data(m->data),n); if(m->offset+n>length)length=(size_t)m->offset+n; sftp_reply_status(m,SSH_FX_OK,"ok"); }
            break;
        }
        case SSH_FXP_CLOSE: sftp_reply_status(m,SSH_FX_OK,"ok"); break;
        default: sftp_reply_status(m,SSH_FX_OP_UNSUPPORTED,"unsupported"); break;
        }
        sftp_client_message_free(m);
    }
end:
    if(s) sftp_server_free(s);
    free(data);
    ssh_set_blocking(session,0);
}
