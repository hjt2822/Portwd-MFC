#include <winsock2.h>
#include "sftp_client.h"
#include "mock_sshd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static pf_sftp_snapshot snap;
static int failures;
static pf_sftp_snapshot incremental;
static pf_sftp_snapshot missed_disconnect;
static void check(int ok,const char *name) { printf("%s %s\n",ok?"ok":"FAIL",name); if(!ok)failures++; }
static int wait_idle(void) { DWORD start=GetTickCount(); do { pf_sftp_get_snapshot(&snap); if(snap.connected&&!snap.busy)return 1; Sleep(10); } while(GetTickCount()-start<15000); return 0; }
static void write_local(const wchar_t *path,const void *buf,DWORD size) { DWORD n; HANDLE h=CreateFileW(path,GENERIC_WRITE,0,NULL,CREATE_ALWAYS,0,NULL); WriteFile(h,buf,size,&n,NULL); CloseHandle(h); }
static int equals(const wchar_t *path,const char *data,size_t size) { char *buf=malloc(size+1); DWORD n=0; HANDLE h=CreateFileW(path,GENERIC_READ,0,NULL,OPEN_EXISTING,0,NULL); int rc; ReadFile(h,buf,(DWORD)size+1,&n,NULL); CloseHandle(h); rc=n==size&&!memcmp(buf,data,size); free(buf); return rc; }
int main(void) {
    WSADATA ws; pf_mock_sshd *server=NULL; unsigned short port=0; pf_ssh_options o={0};
    wchar_t root[MAX_PATH],dir[MAX_PATH],local[MAX_PATH],hosts[MAX_PATH];
    char *payload=malloc(512*1024); int ready;
    pf_mock_sftp_modes modes={0};
    WSAStartup(MAKEWORD(2,2),&ws); GetTempPathW(MAX_PATH,root);
    swprintf(dir,MAX_PATH,L"%spf_sftp_mock_%lu",root,GetCurrentProcessId()); CreateDirectoryW(dir,NULL);
    swprintf(hosts,MAX_PATH,L"%ls\\known_hosts",dir); swprintf(local,MAX_PATH,L"%ls\\file.bin",dir);
    for(unsigned i=0;i<512*1024;i++)payload[i]=(char)(i*31);
    check(!pf_mock_sshd_start(&server,"root","mock-only",&port),"loopback fixture starts");
    strcpy(o.host,"127.0.0.1"); strcpy(o.user,"root"); o.port=port; o.password="mock-only"; wcscpy(o.known_hosts,hosts);
    pf_sftp_initialize(); check(!pf_sftp_connect(&o),"independent SFTP connects"); ready=wait_idle(); check(ready,"initial protocol directory listing completes");
    if(ready) {
        check(snap.count==2&&!strcmp(snap.path,"/"),"names types and canonical path returned");
        check(pf_sftp_refresh_snapshot(&incremental,1)==1 &&
            incremental.count==snap.count && !strcmp(incremental.entries[0].name,snap.entries[0].name),
            "forced refresh includes directory entries");
        strcpy(incremental.entries[0].name,"unchanged-entry-sentinel");
        check(pf_sftp_refresh_snapshot(&incremental,0)==0 &&
            !strcmp(incremental.entries[0].name,"unchanged-entry-sentinel"),
            "unchanged directory does not copy entries");
        check(!pf_sftp_request(1,"/",NULL)&&wait_idle() &&
            pf_sftp_refresh_snapshot(&incremental,0)==1 &&
            !strcmp(incremental.entries[0].name,snap.entries[0].name),
            "new listing refreshes directory entries");
        check(!pf_sftp_request(2,"/sample.bin",local)&&wait_idle()&&equals(local,"hello",5),"real SFTP download matches bytes");
        write_local(local,payload,512*1024);
        check(!pf_sftp_request(3,"/new.bin",local)&&wait_idle()&&!strcmp(snap.detail,"传输完成"),"real SFTP upload completes");
        pf_mock_sshd_sftp_modes(server,&modes);
        printf("wire OPEN permissions: %04lo; final new permissions: %04lo\n",
               modes.open_mode, modes.new_mode&07777);
        check((modes.new_mode&07777)==0644 && modes.setstat_count==1 &&
              !modes.write_before_setstat,"new upload sets raw POSIX 0644 before writing");
        write_local(local,"old",3);
        check(!pf_sftp_request(2,"/sample.bin",local)&&wait_idle()&&equals(local,payload,512*1024),"uploaded binary survives short-read download");
        write_local(local,"preserve",8);
        check(!pf_sftp_request(2,"/denied",local)&&wait_idle()&&equals(local,"preserve",8),"remote open error preserves existing destination");
        {
            DWORD start;
            int paused=0;
            pf_mock_sshd_sftp_pause_reads(server,1);
            check(!pf_sftp_request(2,"/sample.bin",local),"cancel fixture download accepted");
            start=GetTickCount();
            do {
                paused=pf_mock_sshd_sftp_read_paused(server);
                if(paused) break;
                Sleep(1);
            } while(GetTickCount()-start<2000);
            check(paused,"download reaches held READ response before cancellation");
            pf_sftp_cancel();
            pf_mock_sshd_sftp_pause_reads(server,0);
            check(wait_idle()&&equals(local,"preserve",8),"cancel download preserves destination");
        }
        check(!pf_sftp_request(1,"/missing",NULL)&&wait_idle(),"listing error returns idle");
        /* Baseline the current listing generation before testing status-only updates. */
        pf_sftp_refresh_snapshot(&incremental,0);
        write_local(local,"replacement",11); pf_sftp_request(3,"/sample.bin",local);
        { DWORD start=GetTickCount(); do { pf_sftp_get_snapshot(&snap); if(snap.overwrite)break; Sleep(10); } while(GetTickCount()-start<5000); }
        check(snap.overwrite,"existing upload requires overwrite decision");
        check(pf_sftp_refresh_snapshot(&incremental,0)==0 &&
            incremental.busy && incremental.overwrite &&
            incremental.sequence==snap.sequence,
            "status-only refresh publishes overwrite decision without listing copy");
        pf_sftp_confirm(0); check(wait_idle(),"reject overwrite returns idle");
        check(pf_sftp_refresh_snapshot(&incremental,0)==0 &&
            !incremental.busy && !incremental.overwrite,
            "status-only refresh clears overwrite decision after rejection");
        pf_sftp_request(3,"/sample.bin",local);
        { DWORD start=GetTickCount(); do { pf_sftp_get_snapshot(&snap); if(snap.overwrite)break; Sleep(10); } while(GetTickCount()-start<5000); }
        pf_sftp_confirm(1); check(wait_idle()&&!strcmp(snap.detail,"传输完成"),"confirmed upload completes");
        pf_mock_sshd_sftp_modes(server,&modes);
        check((modes.existing_mode&07777)==0640 && modes.setstat_count==1,
              "overwrite preserves existing 0640 mode without SETSTAT");
        check(!pf_sftp_request(2,"/sample.bin",local)&&wait_idle()&&equals(local,"replacement",11),"confirmed overwrite verified through protocol");
    }
    pf_sftp_get_snapshot(&missed_disconnect);
    strcpy(missed_disconnect.entries[0].name,"prior-session-sentinel");
    pf_sftp_disconnect();
    check(pf_sftp_refresh_snapshot(&incremental,0)==1 &&
        !incremental.connected && incremental.count==0 && !incremental.path[0],
        "disconnect refresh clears directory metadata");
    {
        unsigned disconnected_sequence=incremental.sequence;
        check(!pf_sftp_connect(&o)&&wait_idle(),"SFTP reconnect completes");
        check(pf_sftp_refresh_snapshot(&incremental,0)==1 &&
            incremental.sequence==disconnected_sequence+2u && incremental.connected &&
            incremental.count==snap.count && !strcmp(incremental.path,snap.path),
            "reconnect advances generation for reset and initial listing");
        check(pf_sftp_refresh_snapshot(&missed_disconnect,0)==1 &&
            !strcmp(missed_disconnect.entries[0].name,snap.entries[0].name),
            "consumer that missed disconnect refreshes prior-session entries");
    }
    pf_sftp_destroy(); pf_mock_sshd_stop(server); DeleteFileW(local); DeleteFileW(hosts); RemoveDirectoryW(dir); free(payload); WSACleanup();
    printf("%d failure(s)\n",failures); return failures?1:0;
}
