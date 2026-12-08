#include <winsock2.h>
#include "ui_sftp.h"
#include "ui_theme.h"
#include "ui_controls.h"
#include "../sftp_client.h"
#include "../app.h"
#include "../util.h"
#include <commctrl.h>
#include <commdlg.h>
#include <uxtheme.h>
#include <stdio.h>
#include <string.h>

/* A single child window owns the themed chrome and native keyboard controls.
   The public interface and SFTP worker ownership remain unchanged. */
static HWND parent_window, panel_window, header_window, controls[11];
static pf_sftp_snapshot snapshot;
static unsigned sequence;
static int needs_full_refresh = 1;
static int prompted, current_theme = -1;
static UINT current_dpi;
static HBRUSH input_brush;
static HIMAGELIST row_spacing;
static HWND hovered_button;
static int hovered_row = -1;
static RECT list_rect, footer_rect;
static LRESULT CALLBACK panel_proc(HWND, UINT, WPARAM, LPARAM);

/* 功能：把字节数格式化为带单位的可读文本（B / KB / MB / GB）。 */
static void format_size(unsigned long long size, wchar_t *text, size_t cap)
{
    if (size < 1024) _snwprintf(text, cap, L"%llu B", size);
    else if (size < 1024ULL * 1024) _snwprintf(text, cap, L"%.1f KB", (double)size / 1024);
    else if (size < 1024ULL * 1024 * 1024) _snwprintf(text, cap, L"%.1f MB", (double)size / (1024 * 1024));
    else _snwprintf(text, cap, L"%.2f GB", (double)size / (1024 * 1024 * 1024));
}

/* 功能：按连接/忙碌状态和当前选中项启用或禁用各控件。 */
static void sync_enabled(void)
{
    int ready = snapshot.connected && !snapshot.busy;
    int selected = ListView_GetNextItem(controls[7], -1, LVNI_SELECTED);
    for (int i = 2; i < 8; i++) EnableWindow(controls[i], ready);
    EnableWindow(controls[5], ready && selected >= 0 &&
        (unsigned)selected < snapshot.count && snapshot.entries[selected].type == 1);
    EnableWindow(controls[10], ready);
    EnableWindow(controls[9], snapshot.busy);
    EnableWindow(controls[0], !snapshot.connected && !snapshot.busy);
    /* Disconnect is also the recovery action for a failed connection. */
    EnableWindow(controls[1], snapshot.connected || snapshot.detail[0]);
}

/* 功能：主题、DPI 或语言环境变化时同步控件字体、列表颜色和行高。 */
static void sync_theme(void)
{
    if (current_theme == (int)pf_theme_kind_cur() && current_dpi == pf_theme_dpi()) return;
    current_theme = (int)pf_theme_kind_cur(); current_dpi = pf_theme_dpi();
    HBRUSH next_brush = CreateSolidBrush(pf_theme_cur.bg_input);
    if (next_brush) { DeleteObject(input_brush); input_brush = next_brush; }
    /* An empty small-image list supplies DPI-aware row spacing without
       replacing the native list's text, selection or keyboard semantics. */
    HIMAGELIST next_spacing = ImageList_Create(pf_ui_px(1), pf_ui_px(32), ILC_COLOR32, 1, 1);
    if (next_spacing) {
        ListView_SetImageList(controls[7], next_spacing, LVSIL_SMALL);
        if (row_spacing) ImageList_Destroy(row_spacing);
        row_spacing = next_spacing;
    }
    for (int i = 0; i < 11; i++) if (controls[i])
        SendMessageW(controls[i], WM_SETFONT,
            (WPARAM)(i == 6 ? pf_theme_cur.mono : pf_theme_cur.body), TRUE);
    ListView_SetBkColor(controls[7], pf_theme_cur.panel);
    ListView_SetTextBkColor(controls[7], pf_theme_cur.panel);
    ListView_SetTextColor(controls[7], pf_theme_cur.text);
    SetWindowTheme(controls[7], L"", L"");
    SetWindowTheme(ListView_GetHeader(controls[7]), L"", L"");
    RedrawWindow(panel_window, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

/* 功能：移动指定控件并重绘，宽高至少为 1。 */
static void place(int i, int x, int y, int w, int h)
{
    MoveWindow(controls[i], x, y, w > 0 ? w : 1, h > 0 ? h : 1, TRUE);
}

/* 功能：按面板客户区尺寸排布 SFTP 各控件，并调整文件列表各列宽度。 */
static void panel_layout(void)
{
    RECT rc; int p = pf_ui_px(16), gap = pf_ui_px(8), h = pf_ui_px(30);
    int w, y, button = pf_ui_px(76), path_y;
    GetClientRect(panel_window, &rc); w = rc.right;
    place(0, w-p-pf_ui_px(172), p, pf_ui_px(92), h);
    place(1, w-p-pf_ui_px(72), p, pf_ui_px(72), h);
    y = pf_ui_px(76);
    place(2, p, y, pf_ui_px(60), h);
    place(3, p+pf_ui_px(68), y, pf_ui_px(60), h);
    place(4, w-p-pf_ui_px(180), y, pf_ui_px(86), h);
    place(5, w-p-pf_ui_px(86), y, pf_ui_px(86), h);
    /* Keep editable paths on their own row: no clipping at minimum width. */
    path_y = y+h+gap;
    place(6, p+pf_ui_px(8), path_y+pf_ui_px(6), w-2*p-button-gap-pf_ui_px(16), h-pf_ui_px(10));
    place(10, w-p-button, path_y, button, h);
    list_rect = (RECT){p, path_y+h+pf_ui_px(12), w-p, rc.bottom-pf_ui_px(86)};
    if (list_rect.bottom < list_rect.top+pf_ui_px(48)) list_rect.bottom=list_rect.top+pf_ui_px(48);
    place(7,list_rect.left,list_rect.top,list_rect.right-list_rect.left,list_rect.bottom-list_rect.top);
    footer_rect = (RECT){p,list_rect.bottom+pf_ui_px(10),w-p,rc.bottom-p};
    place(9,w-p-pf_ui_px(86),footer_rect.top+pf_ui_px(2),pf_ui_px(86),h);
    RECT client;
    GetClientRect(controls[7], &client);
    int name_width = client.right - pf_ui_px(184);
    ListView_SetColumnWidth(controls[7],0,name_width > pf_ui_px(96) ? name_width : pf_ui_px(96));
    ListView_SetColumnWidth(controls[7],1,pf_ui_px(88));
    ListView_SetColumnWidth(controls[7],2,pf_ui_px(96));
}

/* 功能：子控件子类化过程：绘制页眉、列表与边线，处理悬停、焦点和键盘导航。 */
static LRESULT CALLBACK path_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                 UINT_PTR id, DWORD_PTR data)
{
    (void)id; (void)data;
    if (msg == WM_NCPAINT && hwnd == header_window) {
        RECT rc; GetWindowRect(hwnd,&rc); OffsetRect(&rc,-rc.left,-rc.top);
        HDC dc=GetWindowDC(hwnd);
        pf_ui_frame(dc,&rc,pf_theme_cur.panel_2);
        pf_ui_line(dc,0,rc.bottom-1,rc.right,rc.bottom-1,pf_theme_cur.line);
        ReleaseDC(hwnd,dc); return 0;
    }
    if (msg == WM_ERASEBKGND && hwnd == header_window) {
        RECT rc; GetClientRect(hwnd,&rc); pf_ui_fill((HDC)wp,&rc,pf_theme_cur.panel_2); return 1;
    }
    if ((msg == WM_PAINT || msg == WM_PRINTCLIENT) && hwnd == header_window) {
        PAINTSTRUCT ps; HDC dc=msg==WM_PAINT?BeginPaint(hwnd,&ps):(HDC)wp; RECT rc;
        GetClientRect(hwnd,&rc); pf_ui_fill(dc,&rc,pf_theme_cur.panel_2);
        for(int column=0;column<Header_GetItemCount(hwnd);column++) {
            RECT cell; wchar_t label[64]; HDITEMW item={0};
            Header_GetItemRect(hwnd,column,&cell);
            item.mask=HDI_TEXT; item.pszText=label; item.cchTextMax=64;
            Header_GetItem(hwnd,column,&item);
            cell.left+=pf_ui_px(column==0?32:10); cell.right-=pf_ui_px(10);
            pf_ui_text(dc,pf_theme_cur.body,pf_theme_cur.table_head,label,cell,
                DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|DT_NOPREFIX|(column==2?DT_RIGHT:DT_LEFT));
        }
        pf_ui_line(dc,0,rc.bottom-1,rc.right,rc.bottom-1,pf_theme_cur.line);
        if(msg==WM_PAINT) EndPaint(hwnd,&ps);
        return 0;
    }
    if ((msg == WM_PAINT || msg == WM_PRINTCLIENT) && hwnd == controls[7]) {
        LRESULT result=DefSubclassProc(hwnd,msg,wp,lp);
        RECT header,client; GetWindowRect(header_window,&header);
        MapWindowPoints(NULL,hwnd,(POINT *)&header,2); GetClientRect(hwnd,&client);
        RECT edge={0,header.bottom-pf_ui_px(2),client.right,header.bottom+pf_ui_px(1)};
        HDC dc=msg==WM_PRINTCLIENT?(HDC)wp:GetDC(hwnd);
        pf_ui_fill(dc,&edge,pf_theme_cur.line);
        if(msg==WM_PAINT) ReleaseDC(hwnd,dc);
        return result;
    }
    if (hwnd == header_window) return DefSubclassProc(hwnd,msg,wp,lp);
    if (msg == WM_MOUSEMOVE) {
        TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&track);
        if (hwnd == controls[7]) {
            LVHITTESTINFO hit = {0};
            hit.pt.x = (short)LOWORD(lp); hit.pt.y = (short)HIWORD(lp);
            int row = ListView_HitTest(hwnd, &hit);
            if (row != hovered_row) { hovered_row = row; InvalidateRect(hwnd, NULL, FALSE); }
        } else if (hwnd != controls[6] && hovered_button != hwnd) {
            hovered_button = hwnd; InvalidateRect(hwnd, NULL, FALSE);
        }
    }
    if (msg == WM_MOUSELEAVE) {
        if (hwnd == controls[7]) hovered_row = -1;
        else if (hovered_button == hwnd) hovered_button = NULL;
        InvalidateRect(hwnd, NULL, FALSE);
    }
    if (msg == WM_ENABLE) {
        if (!wp && hovered_button == hwnd) hovered_button = NULL;
        InvalidateRect(hwnd, NULL, FALSE);
    }
    if (msg == WM_KEYDOWN && wp == VK_TAB) {
        HWND next=GetNextDlgTabItem(panel_window,hwnd,(GetKeyState(VK_SHIFT)&0x8000)!=0);
        if(next) SetFocus(next);
        return 0;
    }
    if (hwnd==controls[6] && msg == WM_KEYDOWN && wp == VK_RETURN) { pf_ui_sftp_command(8110); return 0; }
    if (msg == WM_CHAR && (wp == VK_TAB || (hwnd==controls[6] && wp==VK_RETURN))) return 0;
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS) InvalidateRect(panel_window,NULL,FALSE);
    return DefSubclassProc(hwnd,msg,wp,lp);
}

/* 功能：创建（首次调用）并显示/隐藏 SFTP 面板，在可见时定位并同步布局。 */
void pf_ui_sftp_layout(HWND parent, RECT area, int visible)
{
    parent_window = parent;
    if (!panel_window) {
        WNDCLASSW wc = {0}; wc.lpfnWndProc=panel_proc; wc.hInstance=GetModuleHandleW(NULL);
        wc.lpszClassName=L"PortFwdSftpPanel"; wc.hCursor=LoadCursor(NULL,IDC_ARROW);
        RegisterClassW(&wc);
        panel_window=CreateWindowExW(WS_EX_CONTROLPARENT,wc.lpszClassName,L"远程文件",
            WS_CHILD|WS_CLIPCHILDREN,0,0,0,0,parent,NULL,wc.hInstance,NULL);
        for (int i=0;i<11;i++) {
            static const wchar_t *labels[]={L"连接 SFTP",L"断开",L"上级",L"刷新",L"上传文件",L"下载文件",L"",L"",L"",L"取消操作",L"转到"};
            const wchar_t *cls=i==6?L"EDIT":i==7?WC_LISTVIEWW:L"BUTTON";
            DWORD style=WS_CHILD|WS_VISIBLE|WS_TABSTOP;
            if (i==8) continue;
            style |= i==6?ES_AUTOHSCROLL:i==7?(LVS_REPORT|LVS_SINGLESEL|LVS_SHOWSELALWAYS):BS_OWNERDRAW;
            controls[i]=CreateWindowExW(0,cls,labels[i],style,0,0,0,0,panel_window,
                (HMENU)(INT_PTR)(8100+i),wc.hInstance,NULL);
        }
        SendMessageW(controls[6],EM_SETLIMITTEXT,PF_SFTP_PATH-1,0);
        SendMessageW(controls[6],EM_SETCUEBANNER,0,(LPARAM)L"输入远程目录路径，回车转到");
        for(int i=0;i<11;i++) if(controls[i]) SetWindowSubclass(controls[i],path_proc,1,0);
        ListView_SetExtendedListViewStyle(controls[7],LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER);
        for (int i=0;i<3;i++) {
            LVCOLUMNW c={0}; c.mask=LVCF_TEXT|LVCF_WIDTH|LVCF_FMT; c.cx=pf_ui_px(120);
            c.pszText=i==0?L"文件名":i==1?L"类型":L"大小"; c.fmt=i==2?LVCFMT_RIGHT:LVCFMT_LEFT;
            ListView_InsertColumn(controls[7],i,&c);
        }
        header_window=ListView_GetHeader(controls[7]);
        SetWindowSubclass(header_window,path_proc,1,0);
        sync_theme(); sync_enabled();
    }
    if (visible) {
        area.left+=pf_ui_px(16); area.right-=pf_ui_px(16); area.bottom-=pf_ui_px(16);
        SetWindowPos(panel_window,NULL,area.left,area.top,area.right-area.left,area.bottom-area.top,
                     SWP_NOZORDER|SWP_NOACTIVATE);
        sync_theme(); panel_layout();
    }
    ShowWindow(panel_window,visible?SW_SHOWNA:SW_HIDE);
}

/* 功能：绘制面板背景、标题、状态徽章、路径框、状态文字和传输进度条。 */
static void paint_panel(HDC dc)
{
    RECT rc, r, path; wchar_t text[1200], done[48], total[48];
    int p=pf_ui_px(16), end;
    GetClientRect(panel_window,&rc);
    pf_ui_fill(dc,&rc,pf_theme_cur.bg);
    pf_ui_card(dc,rc,0);
    r=(RECT){p,p,rc.right-p-pf_ui_px(184),p+pf_ui_px(24)};
    pf_ui_text(dc,pf_theme_cur.body_semi,pf_theme_cur.text,L"远程文件",r,DT_SINGLELINE|DT_VCENTER);
    r.top+=pf_ui_px(28); r.bottom=r.top+pf_ui_px(20);
    pf_ui_text(dc,pf_theme_cur.body,pf_theme_cur.muted,L"独立 SFTP 会话，不影响端口转发",r,DT_SINGLELINE|DT_END_ELLIPSIS);
    r=(RECT){p+pf_ui_px(76),p,rc.right-p-pf_ui_px(184),p+pf_ui_px(24)};
    if(r.right-r.left>=pf_ui_px(100)) {
        r.right=r.left+pf_ui_px(120);
        pf_ui_badge(dc,r,snapshot.busy?L"正在处理":snapshot.connected?L"SFTP 已连接":L"SFTP 未连接",
            snapshot.busy?PF_BADGE_BUSY:snapshot.connected?PF_BADGE_ON:PF_BADGE_IDLE);
    }
    GetWindowRect(controls[6],&path); MapWindowPoints(NULL,panel_window,(POINT *)&path,2);
    InflateRect(&path,pf_ui_px(8),pf_ui_px(5));
    pf_ui_round(dc,path,pf_theme_cur.radius_button,pf_theme_cur.bg_input,
                GetFocus()==controls[6]?pf_theme_cur.lime:pf_theme_cur.line_2);
    pf_ui_line(dc,p,footer_rect.top-pf_ui_px(6),rc.right-p,footer_rect.top-pf_ui_px(6),pf_theme_cur.line);
    if(pf_utf8_to_wide(snapshot.detail,text,1200)) wcscpy(text,L"状态文本无法显示");
    if(!text[0]) wcscpy(text,L"使用左侧连接信息建立独立 SFTP 会话");
    r=footer_rect; r.right-=pf_ui_px(100); r.bottom=r.top+pf_ui_px(34);
    pf_ui_text(dc,pf_theme_cur.body,pf_theme_cur.muted,text,r,DT_WORDBREAK|DT_END_ELLIPSIS);
    r.top=footer_rect.top+pf_ui_px(34); r.bottom=r.top+pf_ui_px(3);
    if(snapshot.connected && snapshot.total) {
        RECT track=r;
        pf_ui_round(dc,track,pf_ui_px(2),pf_theme_cur.line,PF_COLOR_NONE);
        double fraction=(double)snapshot.done/(double)snapshot.total;
        if(fraction>1) fraction=1;
        end=r.left+(int)((r.right-r.left)*fraction);
        r.right=end;
        if(r.right>r.left) pf_ui_round(dc,r,pf_ui_px(2),pf_theme_cur.lime,PF_COLOR_NONE);
    }
    r=footer_rect; r.top+=pf_ui_px(42);
    if(snapshot.connected && snapshot.total) {
        format_size(snapshot.done,done,48); format_size(snapshot.total,total,48);
        _snwprintf(text,1200,L"%ls / %ls   ·   %.0f%%",done,total,
                   100.0*(double)snapshot.done/(double)snapshot.total);
    } else _snwprintf(text,1200,L"%u 项   ·   双击目录进入，选择文件后下载",snapshot.connected?snapshot.count:0);
    pf_ui_text(dc,pf_theme_cur.body_sm,pf_theme_cur.muted,text,r,DT_SINGLELINE|DT_END_ELLIPSIS);
}

/* 功能：自绘文件列表的一行：底色、文件/目录图标、各列文本和选中标记。 */
static void paint_file_row(NMLVCUSTOMDRAW *draw)
{
    int index=(int)draw->nmcd.dwItemSpec;
    int selected=ListView_GetItemState(controls[7],index,LVIS_SELECTED);
    RECT row;
    ListView_GetItemRect(controls[7],index,&row,LVIR_BOUNDS);
    COLORREF fill=selected?pf_theme_cur.chip_on_bg:
        index==hovered_row?pf_theme_cur.panel_hover:
        (index&1)?pf_theme_cur.bg_soft:pf_theme_cur.panel;
    pf_ui_fill(draw->nmcd.hdc,&row,fill);
    for(int column=0;column<3;column++) {
        RECT cell; wchar_t label[1200];
        ListView_GetSubItemRect(controls[7],index,column,LVIR_BOUNDS,&cell);
        if(column==0) cell.right=cell.left+ListView_GetColumnWidth(controls[7],0);
        cell.left+=pf_ui_px(10); cell.right-=pf_ui_px(10);
        if(column==0) {
            RECT icon={cell.left,cell.top+pf_ui_px(10),cell.left+pf_ui_px(12),cell.top+pf_ui_px(22)};
            int folder=(unsigned)index<snapshot.count && snapshot.entries[index].type==2;
            COLORREF ink=folder?pf_theme_cur.lime:pf_theme_cur.muted;
            if(folder) {
                RECT tab=icon; tab.right=tab.left+pf_ui_px(6); tab.bottom=tab.top+pf_ui_px(3);
                pf_ui_fill(draw->nmcd.hdc,&tab,ink); icon.top+=pf_ui_px(2);
            } else icon.right-=pf_ui_px(3);
            pf_ui_frame(draw->nmcd.hdc,&icon,ink);
            cell.left+=pf_ui_px(22);
        }
        ListView_GetItemText(controls[7],index,column,label,1200);
        pf_ui_text(draw->nmcd.hdc,pf_theme_cur.body,
            column==0?pf_theme_cur.text:pf_theme_cur.muted,label,cell,
            DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|DT_NOPREFIX|(column==2?DT_RIGHT:DT_LEFT));
    }
    if(selected) {
        RECT marker=row; marker.right=marker.left+pf_ui_px(2);
        pf_ui_fill(draw->nmcd.hdc,&marker,pf_theme_cur.lime);
        if(GetFocus()==controls[7]) pf_ui_frame(draw->nmcd.hdc,&row,pf_theme_cur.chip_on_line);
    }
}

/* 功能：面板窗口过程：处理绘制、按钮自绘、命令转发、列表通知和销毁清理。 */
static LRESULT CALLBACK panel_proc(HWND window,UINT msg,WPARAM wp,LPARAM lp)
{
    switch(msg) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc=BeginPaint(window,&ps); paint_panel(dc); EndPaint(window,&ps); return 0;
    }
    case WM_CTLCOLOREDIT: case WM_CTLCOLORSTATIC:
        SetTextColor((HDC)wp,pf_theme_cur.text); SetBkColor((HDC)wp,pf_theme_cur.bg_input);
        return (LRESULT)input_brush;
    case WM_DRAWITEM: {
        DRAWITEMSTRUCT *d=(DRAWITEMSTRUCT *)lp; wchar_t label[64];
        GetWindowTextW(d->hwndItem,label,64);
        pf_part_state state=(d->itemState&ODS_DISABLED)?PF_PART_DISABLED:
            (d->itemState&ODS_SELECTED)?PF_PART_PRESSED:
            hovered_button==d->hwndItem?PF_PART_HOVER:PF_PART_NORMAL;
        /* Owner-draw buttons own their entire rectangle, including the pixels
           outside rounded corners. Never leave those to COLOR_BTNFACE. */
        pf_ui_fill(d->hDC,&d->rcItem,pf_theme_cur.panel);
        pf_button_kind kind=(d->CtlID==8104 || (d->CtlID==8100 && !snapshot.connected))?
            PF_BUTTON_PRIMARY:PF_BUTTON_SECONDARY;
        pf_ui_button(d->hDC,d->rcItem,label,kind,state);
        if(d->itemState&ODS_FOCUS) { RECT r=d->rcItem; InflateRect(&r,-pf_ui_px(3),-pf_ui_px(3)); pf_ui_frame(d->hDC,&r,pf_theme_cur.lime); }
        return TRUE;
    }
    case WM_COMMAND:
        if(HIWORD(wp)==BN_CLICKED) {
            if(LOWORD(wp)==8100) SendMessageW(parent_window,WM_COMMAND,wp,lp);
            else pf_ui_sftp_command(LOWORD(wp));
            return 0;
        }
        break;
    case WM_NOTIFY: {
        NMHDR *hdr=(NMHDR *)lp;
        if(hdr->hwndFrom==controls[7]) {
            if(hdr->code==NM_DBLCLK || hdr->code==NM_RETURN) { pf_ui_sftp_activate(); return 0; }
            if(hdr->code==LVN_ITEMCHANGED) { sync_enabled(); return 0; }
            if(hdr->code==LVN_GETEMPTYMARKUP) {
                NMLVEMPTYMARKUP *e=(NMLVEMPTYMARKUP *)lp; e->dwFlags=EMF_CENTERED;
                /* Empty-state text is drawn below with theme colours. */
                e->szMarkup[0]=L'\0'; return TRUE;
            }
            if(hdr->code==NM_CUSTOMDRAW) {
                NMLVCUSTOMDRAW *d=(NMLVCUSTOMDRAW *)lp;
                if(d->nmcd.dwDrawStage==CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW|CDRF_NOTIFYPOSTPAINT;
                if(d->nmcd.dwDrawStage==CDDS_POSTPAINT) {
                    RECT unused,header; GetClientRect(controls[7],&unused);
                    GetWindowRect(header_window,&header);
                    unused.top=header.bottom-header.top;
                    RECT edge={0,unused.top-pf_ui_px(2),unused.right,unused.top};
                    pf_ui_fill(d->nmcd.hdc,&edge,pf_theme_cur.line);
                    int count=ListView_GetItemCount(controls[7]);
                    if(count) {
                        RECT last;
                        ListView_GetItemRect(controls[7],count-1,&last,LVIR_BOUNDS);
                        if(last.bottom>unused.top) unused.top=last.bottom;
                    }
                    /* Disabled native lists otherwise erase their unused
                       area with the system face colour during transfers. */
                    if(unused.bottom>unused.top) pf_ui_fill(d->nmcd.hdc,&unused,pf_theme_cur.panel);
                    if(count) return CDRF_DODEFAULT;
                    RECT empty=unused;
                    pf_ui_fill(d->nmcd.hdc,&empty,pf_theme_cur.panel);
                    pf_ui_empty(d->nmcd.hdc,empty,
                        !snapshot.connected?L"尚未连接 SFTP":snapshot.busy?L"正在读取远程目录…":L"此目录为空",
                        !snapshot.connected?L"点击“连接 SFTP”浏览远程文件":snapshot.busy?L"目录内容将在读取后显示":L"点击“上传文件”添加文件");
                    return CDRF_DODEFAULT;
                }
                if(d->nmcd.dwDrawStage==CDDS_ITEMPREPAINT) {
                    paint_file_row(d);
                    return CDRF_SKIPDEFAULT;
                }
            }
        }
        break;
    }
    case WM_DESTROY:
        ListView_SetImageList(controls[7],NULL,LVSIL_SMALL);
        if (row_spacing) ImageList_Destroy(row_spacing);
        row_spacing=NULL; hovered_button=NULL; header_window=NULL; hovered_row=-1;
        DeleteObject(input_brush); input_brush=NULL; panel_window=NULL;
        memset(controls,0,sizeof(controls)); current_theme=-1; current_dpi=0;
        needs_full_refresh=1;
        return 0;
    }
    return DefWindowProcW(window,msg,wp,lp);
}

/* 功能：轮询 SFTP 快照，必要时刷新文件列表和面板，并处理覆盖确认提示。 */
void pf_ui_sftp_poll(void)
{
    int old_connected=snapshot.connected,old_busy=snapshot.busy;
    unsigned long long old_done=snapshot.done,old_total=snapshot.total;
    char old_detail[512]; wchar_t text[PF_SFTP_PATH];
    if(!controls[0]) return;
    strcpy(old_detail,snapshot.detail);
    pf_sftp_refresh_snapshot(&snapshot,needs_full_refresh);
    if(needs_full_refresh || sequence!=snapshot.sequence || old_connected!=snapshot.connected) {
        needs_full_refresh=0;
        sequence=snapshot.sequence; hovered_row=-1;
        SendMessageW(controls[7],WM_SETREDRAW,FALSE,0); ListView_DeleteAllItems(controls[7]);
        if(pf_utf8_to_wide(snapshot.path,text,PF_SFTP_PATH)) wcscpy(text,L"[路径无法显示]");
        SetWindowTextW(controls[6],text);
        for(unsigned i=0;snapshot.connected && i<snapshot.count;i++) {
            LVITEMW item={0}; item.mask=LVIF_TEXT; item.iItem=(int)i;
            if(pf_utf8_to_wide(snapshot.entries[i].name,text,1200)) wcscpy(text,L"[非 UTF-8 文件名]");
            item.pszText=text; ListView_InsertItem(controls[7],&item);
            ListView_SetItemText(controls[7],i,1,snapshot.entries[i].type==2?L"目录":snapshot.entries[i].type==1?L"文件":snapshot.entries[i].type==3?L"符号链接":L"其他");
            if(snapshot.entries[i].type==2) wcscpy(text,L"—"); else format_size(snapshot.entries[i].size,text,1200);
            ListView_SetItemText(controls[7],i,2,text);
        }
        SendMessageW(controls[7],WM_SETREDRAW,TRUE,0); InvalidateRect(controls[7],NULL,TRUE);
        InvalidateRect(panel_window,NULL,FALSE);
    }
    sync_enabled();
    if(old_connected!=snapshot.connected || old_busy!=snapshot.busy || old_done!=snapshot.done ||
       old_total!=snapshot.total || strcmp(old_detail,snapshot.detail)) InvalidateRect(panel_window,NULL,FALSE);
    if(snapshot.overwrite&&!prompted) {
        prompted=1;
        pf_sftp_confirm(MessageBoxW(parent_window,L"远程文件已存在，是否覆盖？取消或失败可能留下部分远程文件。",
            L"SFTP 上传覆盖确认",MB_YESNO|MB_ICONQUESTION)==IDYES);
    }
    if(!snapshot.overwrite) prompted=0;
}
/* 功能：把文件名拼接为远程路径；名称非法（空、含分隔符或为 . / ..）时返回 -1。 */
static int join(const char *name,char *dst,size_t cap) {
    if(!name || !name[0] || strchr(name,'/') || strchr(name,'\\') || !strcmp(name,".") || !strcmp(name,"..")) return -1;
    return snprintf(dst,cap,"%s%s%s",snapshot.path,strcmp(snapshot.path,"/")?"/":"",name)>=(int)cap?-1:0;
}
/* 功能：双击/回车打开选中项：目录或符号链接则请求进入该路径。 */
void pf_ui_sftp_activate(void) {
    int i=ListView_GetNextItem(controls[7],-1,LVNI_SELECTED); char path[PF_SFTP_PATH];
    if(!snapshot.busy && i>=0 && (unsigned)i<snapshot.count && (snapshot.entries[i].type==2 || snapshot.entries[i].type==3) && !join(snapshot.entries[i].name,path,sizeof(path))) pf_sftp_request(1,path,NULL);
}
/* 功能：执行 SFTP 面板命令：断开、取消、上级目录、刷新/转到、上传和下载。 */
void pf_ui_sftp_command(unsigned id) {
    char remote[PF_SFTP_PATH]; wchar_t local[32768]={0};
    int selected=ListView_GetNextItem(controls[7],-1,LVNI_SELECTED);
    if(id==8101) { pf_app_sftp_disconnect(); return; }
    if(id==8109) { pf_sftp_cancel(); return; }
    if(!snapshot.connected || snapshot.busy) return;
    if(id==8102) { if(snprintf(remote,sizeof(remote),"%s/..",snapshot.path)<(int)sizeof(remote)) pf_sftp_request(1,remote,NULL); }
    else if(id==8103 || id==8110) {
        wchar_t path[PF_SFTP_PATH]; GetWindowTextW(controls[6],path,PF_SFTP_PATH);
        if(!pf_wide_to_utf8(path,remote,sizeof(remote))) pf_sftp_request(1,remote,NULL);
    } else if(id==8104 || id==8105) {
        OPENFILENAMEW ofn={0}; ofn.lStructSize=sizeof(ofn); ofn.hwndOwner=parent_window; ofn.lpstrFile=local; ofn.nMaxFile=32768;
        ofn.lpstrFilter=L"所有文件\0*.*\0\0"; ofn.Flags=OFN_EXPLORER|OFN_NOCHANGEDIR|OFN_PATHMUSTEXIST;
        if(id==8104) {
            wchar_t *base; char name[1024]; ofn.Flags|=OFN_FILEMUSTEXIST;
            if(!GetOpenFileNameW(&ofn)) return;
            base=wcsrchr(local,L'\\'); base=base?base+1:local;
            if(pf_wide_to_utf8(base,name,sizeof(name)) || join(name,remote,sizeof(remote))) return;
            pf_sftp_request(3,remote,local);
        } else {
            if(selected<0 || (unsigned)selected>=snapshot.count || snapshot.entries[selected].type!=1 || join(snapshot.entries[selected].name,remote,sizeof(remote))) return;
            /* Explicit empty destination picker: never interpret remote names as local paths. */
            ofn.Flags|=OFN_OVERWRITEPROMPT;
            if(GetSaveFileNameW(&ofn)) pf_sftp_request(2,remote,local);
        }
    }
}
