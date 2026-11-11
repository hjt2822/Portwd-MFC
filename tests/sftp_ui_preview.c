/* Offline UI acceptance harness: no SSH, credentials or production config. */
#include <winsock2.h>
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <assert.h>
#include "../src/sftp_client.h"
#include "../src/ui/ui_theme.h"
#include "../src/ui/ui_sftp.h"
static pf_sftp_snapshot sample;
void pf_sftp_get_snapshot(pf_sftp_snapshot *out) { *out=sample; }
int pf_sftp_refresh_snapshot(pf_sftp_snapshot *out,int force_entries) {
    (void)force_entries; *out=sample; return 1;
}
void pf_sftp_confirm(int yes) { (void)yes; }
void pf_sftp_cancel(void) { sample.busy=0; strcpy(sample.detail,"操作已取消"); }
int pf_sftp_request(int kind,const char *path,const wchar_t *local) { (void)kind;(void)path;(void)local;return 0; }
int pf_app_sftp_disconnect(void) { sample.connected=0;sample.count=0;sample.sequence++;return 0; }
static void save_bitmap(HWND w,int index) {
    RECT r; HDC dc,mem; HBITMAP bmp; HGDIOBJ old; BITMAPINFO bi={0}; BITMAPFILEHEADER fh={0};
    unsigned char *pixels; DWORD size,written; HANDLE f; wchar_t name[100];
    GetClientRect(w,&r); dc=GetDC(w); mem=CreateCompatibleDC(dc);
    bmp=CreateCompatibleBitmap(dc,r.right,r.bottom);old=SelectObject(mem,bmp);
    PrintWindow(w,mem,PW_CLIENTONLY);
    bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);bi.bmiHeader.biWidth=r.right;
    bi.bmiHeader.biHeight=-r.bottom;bi.bmiHeader.biPlanes=1;bi.bmiHeader.biBitCount=32;
    size=r.right*r.bottom*4;pixels=malloc(size);SelectObject(mem,old);
    GetDIBits(dc,bmp,0,r.bottom,pixels,&bi,DIB_RGB_COLORS);
    fh.bfType=0x4d42;fh.bfOffBits=sizeof(fh)+sizeof(BITMAPINFOHEADER);fh.bfSize=fh.bfOffBits+size;
    swprintf(name,100,L"sftp-a-%d.bmp",index);f=CreateFileW(name,GENERIC_WRITE,0,NULL,CREATE_ALWAYS,0,NULL);
    WriteFile(f,&fh,sizeof(fh),&written,NULL);WriteFile(f,&bi.bmiHeader,sizeof(BITMAPINFOHEADER),&written,NULL);
    WriteFile(f,pixels,size,&written,NULL);CloseHandle(f);free(pixels);DeleteObject(bmp);DeleteDC(mem);ReleaseDC(w,dc);
}
static LRESULT CALLBACK proc(HWND w,UINT m,WPARAM wp,LPARAM lp) {
    if(m==WM_DESTROY){PostQuitMessage(0);return 0;}return DefWindowProcW(w,m,wp,lp);
}
int main(void) {
    INITCOMMONCONTROLSEX ic={sizeof(ic),ICC_LISTVIEW_CLASSES}; WNDCLASSW wc={0}; MSG msg;RECT r;
    InitCommonControlsEx(&ic);SetProcessDPIAware();wc.lpfnWndProc=proc;wc.hInstance=GetModuleHandleW(NULL);
    wc.lpszClassName=L"SftpAcceptance";RegisterClassW(&wc);
    HWND w=CreateWindowW(wc.lpszClassName,L"SFTP A acceptance",WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,
        20,20,1060,720,NULL,NULL,wc.hInstance,NULL);
    pf_theme_init(w);ShowWindow(w,SW_SHOW);
    for(int i=0;i<6;i++) {
        if(i==4) MoveWindow(w,20,20,650,500,TRUE);
        if(i==5) { MoveWindow(w,20,20,1060,720,TRUE); pf_theme_set_dpi(192); }
        pf_theme_apply(i==0?PF_THEME_LIGHT:i==1?PF_THEME_FOREST:PF_THEME_OCEAN);
        memset(&sample,0,sizeof(sample));sample.sequence=i+1; sample.connected=i<3;
        if(sample.connected) {
            strcpy(sample.path,"/home/deploy/releases");sample.count=4;
            strcpy(sample.entries[0].name,"assets");sample.entries[0].type=2;
            strcpy(sample.entries[1].name,"release-2026.11.tar.gz");sample.entries[1].type=1;sample.entries[1].size=26004684;
            strcpy(sample.entries[2].name,"部署配置.conf");sample.entries[2].type=1;sample.entries[2].size=2400;
            strcpy(sample.entries[3].name,"README.md");sample.entries[3].type=1;sample.entries[3].size=1200;
            strcpy(sample.detail,i==1?"正在传输…":"目录已刷新");
            if(i==1){sample.busy=1;sample.done=16120000;sample.total=26004684;}
        }
        GetClientRect(w,&r);pf_ui_sftp_layout(w,r,1);pf_ui_sftp_poll();
        RedrawWindow(w,NULL,NULL,RDW_INVALIDATE|RDW_ALLCHILDREN|RDW_UPDATENOW);
        while(PeekMessageW(&msg,NULL,0,0,PM_REMOVE)){TranslateMessage(&msg);DispatchMessageW(&msg);}
        HWND panel=FindWindowExW(w,NULL,L"PortFwdSftpPanel",NULL);
        HWND list=GetDlgItem(panel,8107),download=GetDlgItem(panel,8105);
        assert(panel && list && download);
        assert(ListView_GetItemCount(list)==(sample.connected?4:0));
        assert(!IsWindowEnabled(download));
        if(sample.connected && !sample.busy) {
            ListView_SetItemState(list,1,LVIS_SELECTED,LVIS_SELECTED);
            assert(IsWindowEnabled(download));
            ListView_SetItemState(list,0,LVIS_SELECTED,LVIS_SELECTED);
            assert(!IsWindowEnabled(download));
        }
        RECT client; GetClientRect(panel,&client);
        for(int id=8100;id<=8110;id++) {
            HWND control=GetDlgItem(panel,id);RECT bounds;if(!control)continue;
            GetWindowRect(control,&bounds);MapWindowPoints(NULL,panel,(POINT*)&bounds,2);
            assert(bounds.left>=0 && bounds.top>=0 && bounds.right<=client.right && bounds.bottom<=client.bottom);
        }
        save_bitmap(w,i);
    }
    /* UINT_MAX is a valid generation, including after panel recreation. */
    sample.connected=1; sample.count=1; sample.sequence=~0u;
    strcpy(sample.entries[0].name,"generation-wrap-entry");
    GetClientRect(w,&r); pf_ui_sftp_layout(w,r,1); pf_ui_sftp_poll();
    {
        HWND panel=FindWindowExW(w,NULL,L"PortFwdSftpPanel",NULL);
        DestroyWindow(panel);
        pf_ui_sftp_layout(w,r,1); pf_ui_sftp_poll();
        panel=FindWindowExW(w,NULL,L"PortFwdSftpPanel",NULL);
        assert(panel && ListView_GetItemCount(GetDlgItem(panel,8107))==1);
    }
    DestroyWindow(w);pf_theme_shutdown();puts("SFTP UI acceptance: 6 renders; selection states, control bounds and generation-wrap recreation checked");return 0;
}
