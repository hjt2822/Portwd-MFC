#include <winsock2.h>
#include "sftp_client.h"
#include "mock_sshd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static pf_sftp_snapshot snap;
static int failures;
static void check(int ok,const char *name) { printf("%s %s\n",ok?"ok":"FAIL",name); if(!ok)failures++; }
static int wait_idle(void) { DWORD start=GetTickCount(); do { pf_sftp_get_snapshot(&snap); if(snap.connected&&!snap.busy)return 1; Sleep(10); } while(GetTickCount()-start<15000); return 0; }
static void write_local(const wchar_t *path,const void *buf,DWORD size) { DWORD n; HANDLE h=CreateFileW(path,GENERIC_WRITE,0,NULL,CREATE_ALWAYS,0,NULL); WriteFile(h,buf,size,&n,NULL); CloseHandle(h); }
static int equals(const wchar_t *path,const char *data,size_t size) { char *buf=malloc(size+1); DWORD n=0; HANDLE h=CreateFileW(path,GENERIC_READ,0,NULL,OPEN_EXISTING,0,NULL); int rc; ReadFile(h,buf,(DWORD)size+1,&n,NULL); CloseHandle(h); rc=n==size&&!memcmp(buf,data,size); free(buf); return rc; }
int main(void) {
    WSADATA ws; pf_mock_sshd *server=NULL; unsigned short port=0; pf_ssh_options o={0};
    wchar_t root[MAX_PATH],dir[MAX_PATH],local[MAX_PATH],hosts[MAX_PATH];
    char *payload=malloc(512*1024); int ready;
    WSAStartup(MAKEWORD(2,2),&ws); GetTempPathW(MAX_PATH,root);
    swprintf(dir,MAX_PATH,L"%spf_sftp_mock_%lu",root,GetCurrentProcessId()); CreateDirectoryW(dir,NULL);
    swprintf(hosts,MAX_PATH,L"%ls\\known_hosts",dir); swprintf(local,MAX_PATH,L"%ls\\file.bin",dir);
    for(unsigned i=0;i<512*1024;i++)payload[i]=(char)(i*31);
    check(!pf_mock_sshd_start(&server,"root","mock-only",&port),"loopback fixture starts");
    strcpy(o.host,"127.0.0.1"); strcpy(o.user,"root"); o.port=port; o.password="mock-only"; wcscpy(o.known_hosts,hosts);
    pf_sftp_initialize(); check(!pf_sftp_connect(&o),"independent SFTP connects"); ready=wait_idle(); check(ready,"initial protocol directory listing completes");
    if(ready) {
        check(snap.count==2&&!strcmp(snap.path,"/"),"names types and canonical path returned");
        check(!pf_sftp_request(2,"/sample.bin",local)&&wait_idle()&&equals(local,"hello",5),"real SFTP download matches bytes");
        write_local(local,payload,512*1024);
        check(!pf_sftp_request(3,"/new.bin",local)&&wait_idle(),"real SFTP upload completes");
        write_local(local,"old",3);
        check(!pf_sftp_request(2,"/sample.bin",local)&&wait_idle()&&equals(local,payload,512*1024),"uploaded binary survives short-read download");
        write_local(local,"preserve",8);
        check(!pf_sftp_request(2,"/denied",local)&&wait_idle()&&equals(local,"preserve",8),"remote open error preserves existing destination");
        pf_sftp_request(2,"/sample.bin",local); Sleep(40); pf_sftp_cancel();
        check(wait_idle()&&equals(local,"preserve",8),"cancel download preserves destination");
        check(!pf_sftp_request(1,"/missing",NULL)&&wait_idle(),"listing error returns idle");
        write_local(local,"replacement",11); pf_sftp_request(3,"/sample.bin",local);
        { DWORD start=GetTickCount(); do { pf_sftp_get_snapshot(&snap); if(snap.overwrite)break; Sleep(10); } while(GetTickCount()-start<5000); }
        check(snap.overwrite,"existing upload requires overwrite decision"); pf_sftp_confirm(0); check(wait_idle(),"reject overwrite returns idle");
        pf_sftp_request(3,"/sample.bin",local);
        { DWORD start=GetTickCount(); do { pf_sftp_get_snapshot(&snap); if(snap.overwrite)break; Sleep(10); } while(GetTickCount()-start<5000); }
        pf_sftp_confirm(1); check(wait_idle(),"confirmed upload completes");
        check(!pf_sftp_request(2,"/sample.bin",local)&&wait_idle()&&equals(local,"replacement",11),"confirmed overwrite verified through protocol");
    }
    pf_sftp_destroy(); pf_mock_sshd_stop(server); DeleteFileW(local); DeleteFileW(hosts); RemoveDirectoryW(dir); free(payload); WSACleanup();
    printf("%d failure(s)\n",failures); return failures?1:0;
}
