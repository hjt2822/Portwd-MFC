/*
 * MFC shell, stage 1.
 *
 * The window skeleton moves to MFC while the existing UI code keeps drawing
 * and handling input unchanged: the client area is still the window created
 * from PF_UI_WINDOW_CLASS with pf_ui_window_proc, now a child of the frame.
 *
 * This file only owns:
 *   - CWinApp and the single-instance check shared with src/main.c
 *   - the frame window: minimum size, child sizing, focus and DPI hand-off
 *   - the close confirmation bridge (the dialog itself lives in ui_main.c)
 *
 * Look and behaviour must stay identical to the Win32 build.
 */

#include <afxwin.h>
#include <commctrl.h>

#include "app.h"
#include "log.h"
#include "ui_main.h"

#define PF_ID_ICON 101

namespace {

HANDLE g_mutex;

/* 功能：单实例检查，规则与 src/main.c 相同：第二个实例负责唤起第一个实例。
   由于 AfxRegisterWndClass 自动生成框架类名，这里按标题（两个外壳都使用
   PF_UI_WINDOW_TITLE）查找框架窗口，并兼容按旧窗口类名查找已运行的 Win32 实例。 */
int claim_single_instance(void)
{
    HANDLE mutex =
        CreateMutexW(NULL, FALSE, L"Local\\PortFwd.SingleInstance");
    HWND existing = NULL;
    int attempt;

    if (mutex == NULL)
        return -1;
    if (GetLastError() != ERROR_ALREADY_EXISTS) {
        g_mutex = mutex;
        return 1;
    }

    for (attempt = 0; attempt < 40 && existing == NULL; attempt++) {
        existing = FindWindowW(NULL, PF_UI_WINDOW_TITLE);
        if (existing == NULL)
            existing = FindWindowW(PF_UI_WINDOW_CLASS, NULL);
        if (existing == NULL)
            Sleep(50);
    }
    if (existing != NULL) {
        HWND ui = FindWindowExW(existing, NULL, PF_UI_WINDOW_CLASS, NULL);

        AllowSetForegroundWindow(ASFW_ANY);
        if (IsIconic(existing))
            ShowWindow(existing, SW_RESTORE);
        SetForegroundWindow(existing);
        if (ui != NULL)
            PostMessageW(ui, PF_WM_APP_RESTORE, 0, 0);
    }
    CloseHandle(mutex);
    return 0;
}

} /* namespace */

class CMainFrame : public CFrameWnd
{
public:
    /* 功能：构造函数，初始化内容窗口句柄为空。 */
    CMainFrame() : m_ui(NULL) {}

    /* 功能：返回承载原有界面代码的内容子窗口句柄。 */
    HWND ui_window(void) const { return m_ui; }

protected:
    BOOL PreCreateWindow(CREATESTRUCT &cs) override;
    afx_msg int OnCreate(LPCREATESTRUCT create);
    afx_msg void OnSize(UINT type, int cx, int cy);
    afx_msg void OnSetFocus(CWnd *old);
    afx_msg void OnGetMinMaxInfo(MINMAXINFO *info);
    afx_msg void OnClose();
    afx_msg LRESULT OnDpiChanged(WPARAM wparam, LPARAM lparam);

    DECLARE_MESSAGE_MAP()

private:
    HWND m_ui;
};

BEGIN_MESSAGE_MAP(CMainFrame, CFrameWnd)
    ON_WM_CREATE()
    ON_WM_SIZE()
    ON_WM_SETFOCUS()
    ON_WM_GETMINMAXINFO()
    ON_WM_CLOSE()
    ON_MESSAGE(WM_DPICHANGED, OnDpiChanged)
END_MESSAGE_MAP()

/* 功能：创建窗口前去掉了 CFrameWnd 默认追加的 WS_EX_CLIENTEDGE，
   否则客户区四周会缩进 2 像素并在内容窗口外画出凹陷边框，与 Win32 外壳不一致。 */
BOOL CMainFrame::PreCreateWindow(CREATESTRUCT &cs)
{
    if (!CFrameWnd::PreCreateWindow(cs))
        return FALSE;
    cs.dwExStyle &= ~WS_EX_CLIENTEDGE;
    return TRUE;
}

/* 功能：创建填充整个客户区的内容子窗口，由原有 ui_main.c 负责绘制与输入。 */
int CMainFrame::OnCreate(LPCREATESTRUCT create)
{
    if (CFrameWnd::OnCreate(create) == -1)
        return -1;

    /* No border and no background of its own: ui_main.c paints every pixel. */
    m_ui = CreateWindowExW(0, PF_UI_WINDOW_CLASS, L"",
                           WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN |
                               WS_CLIPSIBLINGS,
                           0, 0, 0, 0, m_hWnd, NULL,
                           AfxGetInstanceHandle(), NULL);
    if (m_ui == NULL)
        return -1;
    return 0;
}

/* 功能：框架尺寸变化时把内容子窗口调整为铺满新客户区。 */
void CMainFrame::OnSize(UINT type, int cx, int cy)
{
    CFrameWnd::OnSize(type, cx, cy);
    if (m_ui != NULL && cx > 0 && cy > 0)
        ::SetWindowPos(m_ui, NULL, 0, 0, cx, cy,
                       SWP_NOZORDER | SWP_NOACTIVATE);
}

/* 功能：键盘输入归内容窗口所有；只有窗口被激活时框架才会获得焦点，
   此时把焦点转交给内容窗口。 */
void CMainFrame::OnSetFocus(CWnd *old)
{
    if (m_ui != NULL)
        ::SetFocus(m_ui);
    else
        CFrameWnd::OnSetFocus(old);
}

/* 功能：设置最小跟踪尺寸，数值与 Win32 外壳相同，并按工作区收缩以适应小屏幕。 */
void CMainFrame::OnGetMinMaxInfo(MINMAXINFO *info)
{
    pf_ui_min_track_size(m_hWnd, &info->ptMinTrackSize);
}

/* 功能：关闭窗口前询问（最小化到托盘或退出），用户确认退出时关闭应用并销毁窗口。 */
void CMainFrame::OnClose()
{
    if (pf_ui_close_ask() == PF_UI_CLOSE_QUIT) {
        pf_ui_shutdown();
        DestroyWindow();
    }
}

/* 功能：处理框架窗口的 DPI 变化：子窗口收不到 WM_DPICHANGED，
   因此把新 DPI 传递给界面代码，并按建议尺寸重新定位窗口。 */
LRESULT CMainFrame::OnDpiChanged(WPARAM wparam, LPARAM lparam)
{
    RECT *suggested = (RECT *)lparam;

    pf_ui_apply_dpi(HIWORD(wparam));
    SetWindowPos(NULL, suggested->left, suggested->top,
                 suggested->right - suggested->left,
                 suggested->bottom - suggested->top,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    return 0;
}

class CMfcShellApp : public CWinApp
{
public:
    BOOL InitInstance() override;
    int ExitInstance() override;
};

CMfcShellApp theApp;

/* 功能：应用入口：单实例检查、注册界面窗口类、按 DPI 计算尺寸、创建主框架、
   初始化应用层并显示窗口。 */
BOOL CMfcShellApp::InitInstance()
{
    INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_STANDARD_CLASSES};
    HINSTANCE instance = AfxGetInstanceHandle();
    WNDCLASSEXW wc;
    HICON icon;
    HICON icon_small;
    CMainFrame *frame;
    LPCTSTR frame_class;
    UINT dpi;
    RECT rc;

    if (claim_single_instance() == 0)
        return FALSE;

    InitCommonControlsEx(&icc);
    if (!CWinApp::InitInstance())
        return FALSE;

    icon = (HICON)LoadImageW(instance, MAKEINTRESOURCEW(PF_ID_ICON), IMAGE_ICON,
                             GetSystemMetrics(SM_CXICON),
                             GetSystemMetrics(SM_CYICON), 0);
    if (icon == NULL)
        icon = ::LoadIconW(NULL, IDI_APPLICATION);
    icon_small = (HICON)LoadImageW(instance, MAKEINTRESOURCEW(PF_ID_ICON),
                                   IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                   GetSystemMetrics(SM_CYSMICON), 0);

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = pf_ui_window_proc;
    wc.hInstance = instance;
    wc.hIcon = icon;
    wc.hIconSm = icon_small;
    wc.hCursor = ::LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = PF_UI_WINDOW_CLASS;
    if (RegisterClassExW(&wc) == 0)
        return FALSE;

    dpi = GetDpiForSystem();
    if (dpi == 0)
        dpi = 96;
    pf_ui_default_window_rect(dpi, &rc);

    /* A NULL background brush keeps the frame from erasing behind the child
       during resizes. */
    frame_class = AfxRegisterWndClass(CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW,
                                      ::LoadCursorW(NULL, IDC_ARROW),
                                      (HBRUSH)GetStockObject(NULL_BRUSH), icon);

    frame = new CMainFrame();
    /* WS_EX_APPWINDOW explicitly, and the position passed as CW_USEDEFAULT:
       CFrameWnd adds WS_EX_CLIENTEDGE in PreCreateWindow (removed above), and
       CRect would turn CW_USEDEFAULT into a negative size. */
    if (!frame->CreateEx(WS_EX_APPWINDOW, frame_class, PF_UI_WINDOW_TITLE,
                         WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, rc.left,
                         rc.top, rc.right - rc.left, rc.bottom - rc.top, NULL,
                         NULL)) {
        delete frame;
        return FALSE;
    }
    frame->SetIcon(icon, TRUE);
    if (icon_small != NULL)
        frame->SetIcon(icon_small, FALSE);

    /* GetDpiForSystem can report the unscaled value while the process starts
       under PerMonitorV2; the window DPI is authoritative. */
    dpi = GetDpiForWindow(frame->m_hWnd);
    if (dpi != 0) {
        RECT target;

        pf_ui_default_window_rect(dpi, &target);
        frame->SetWindowPos(NULL, target.left, target.top,
                            target.right - target.left,
                            target.bottom - target.top,
                            SWP_NOZORDER | SWP_NOACTIVATE);
    }

    pf_app_init(frame->ui_window());
    pf_ui_prepare();

    m_pMainWnd = frame;
    frame->ShowWindow(m_nCmdShow != 0 ? m_nCmdShow : SW_SHOWNORMAL);
    frame->UpdateWindow();

    pf_log_write(PF_LOG_INFO,
                 "主窗口已启动，DPI=%u，默认尺寸 1200×740（超出工作区时收缩），最小尺寸 1000×660",
                 (unsigned)(dpi != 0 ? dpi : 96));
    return TRUE;
}

/* 功能：退出时关闭并清零单实例互斥量句柄。 */
int CMfcShellApp::ExitInstance()
{
    if (g_mutex != NULL) {
        CloseHandle(g_mutex);
        g_mutex = NULL;
    }
    return CWinApp::ExitInstance();
}
