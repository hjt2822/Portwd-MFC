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

/* Same rule as src/main.c: the second instance raises the first one.
   AfxRegisterWndClass generates the frame class name, so the frame is looked
   up by its title (both shells use PF_UI_WINDOW_TITLE) and by the old class
   name for a Win32 instance that is already running. */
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
    CMainFrame() : m_ui(NULL) {}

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

/* CFrameWnd always asks for WS_EX_CLIENTEDGE, which would shrink the client
   area by 2 pixels on every side and draw a sunken border around the content
   window. The Win32 shell has neither. */
BOOL CMainFrame::PreCreateWindow(CREATESTRUCT &cs)
{
    if (!CFrameWnd::PreCreateWindow(cs))
        return FALSE;
    cs.dwExStyle &= ~WS_EX_CLIENTEDGE;
    return TRUE;
}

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

void CMainFrame::OnSize(UINT type, int cx, int cy)
{
    CFrameWnd::OnSize(type, cx, cy);
    if (m_ui != NULL && cx > 0 && cy > 0)
        ::SetWindowPos(m_ui, NULL, 0, 0, cx, cy,
                       SWP_NOZORDER | SWP_NOACTIVATE);
}

/* Keyboard input belongs to the content window; the frame only gets focus
   when the window is activated. */
void CMainFrame::OnSetFocus(CWnd *old)
{
    if (m_ui != NULL)
        ::SetFocus(m_ui);
    else
        CFrameWnd::OnSetFocus(old);
}

/* Same numbers as the Win32 shell; the minimum is clamped to the work area so
   small screens can still show the whole window. */
void CMainFrame::OnGetMinMaxInfo(MINMAXINFO *info)
{
    pf_ui_min_track_size(m_hWnd, &info->ptMinTrackSize);
}

void CMainFrame::OnClose()
{
    if (pf_ui_close_ask() == PF_UI_CLOSE_QUIT) {
        pf_ui_shutdown();
        DestroyWindow();
    }
}

/* Child windows never receive WM_DPICHANGED, so the new DPI is pushed down. */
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

int CMfcShellApp::ExitInstance()
{
    if (g_mutex != NULL) {
        CloseHandle(g_mutex);
        g_mutex = NULL;
    }
    return CWinApp::ExitInstance();
}
