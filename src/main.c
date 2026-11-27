#include "app.h"
#include "ui_main.h"

#include "log.h"

#include <windows.h>
#include <commctrl.h>

#define PF_ID_ICON 101

static HANDLE g_mutex;

/* Returns 1 when this process owns the instance, 0 when another instance was
   signalled, -1 when the mutex could not be created. */
static int claim_single_instance(void)
{
    HANDLE mutex = CreateMutexW(NULL, FALSE, L"Local\\PortFwd.SingleInstance");
    HWND existing = NULL;
    int attempt;

    if (mutex == NULL)
        return -1;
    if (GetLastError() != ERROR_ALREADY_EXISTS) {
        g_mutex = mutex;
        return 1;
    }

    /* The first instance may still be creating its window. */
    for (attempt = 0; attempt < 40 && existing == NULL; attempt++) {
        existing = FindWindowW(PF_UI_WINDOW_CLASS, NULL);
        if (existing == NULL)
            Sleep(50);
    }
    if (existing != NULL) {
        AllowSetForegroundWindow(ASFW_ANY);
        PostMessageW(existing, PF_WM_APP_RESTORE, 0, 0);
    }
    CloseHandle(mutex);
    return 0;
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR command_line,
                    int show)
{
    INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_STANDARD_CLASSES};
    WNDCLASSEXW wc;
    HWND window;
    MSG message;
    HDC screen;
    RECT rc;
    int claim;
    UINT dpi;
    int result = 0;

    (void)previous;
    (void)command_line;

    claim = claim_single_instance();
    if (claim == 0)
        return 0;

    InitCommonControlsEx(&icc);

    screen = GetDC(NULL);
    dpi = GetDpiForSystem();
    if (dpi == 0 && screen != NULL)
        dpi = (UINT)GetDeviceCaps(screen, LOGPIXELSX);
    if (screen != NULL)
        ReleaseDC(NULL, screen);
    if (dpi == 0)
        dpi = 96;
    pf_ui_default_window_rect(dpi, &rc);

    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = pf_ui_window_proc;
    wc.hInstance = instance;
    wc.hIcon = LoadImageW(instance, MAKEINTRESOURCEW(PF_ID_ICON), IMAGE_ICON,
                          GetSystemMetrics(SM_CXICON),
                          GetSystemMetrics(SM_CYICON), 0);
    if (wc.hIcon == NULL)
        wc.hIcon = LoadIconW(NULL, IDI_APPLICATION);
    wc.hIconSm = LoadImageW(instance, MAKEINTRESOURCEW(PF_ID_ICON), IMAGE_ICON,
                            GetSystemMetrics(SM_CXSMICON),
                            GetSystemMetrics(SM_CYSMICON), 0);
    if (wc.hIconSm == NULL)
        wc.hIconSm = LoadIconW(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = PF_UI_WINDOW_CLASS;

    if (RegisterClassExW(&wc) == 0)
        goto done;

    window = CreateWindowExW(WS_EX_APPWINDOW, PF_UI_WINDOW_CLASS,
                             PF_UI_WINDOW_TITLE,
                             WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                             rc.left, rc.top, rc.right - rc.left,
                             rc.bottom - rc.top,
                             NULL, NULL, instance, NULL);
    if (window == NULL)
        goto done;

    /* GetDpiForSystem can report the unscaled value while the process starts
       under PerMonitorV2; the window DPI is authoritative. */
    dpi = GetDpiForWindow(window);
    if (dpi != 0) {
        RECT target;

        pf_ui_default_window_rect(dpi, &target);
        SetWindowPos(window, NULL, target.left, target.top,
                     target.right - target.left, target.bottom - target.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
    pf_app_init(window);
    pf_ui_prepare();
    ShowWindow(window, show != 0 ? show : SW_SHOWNORMAL);
    UpdateWindow(window);

    pf_log_write(PF_LOG_INFO,
                 "主窗口已启动，DPI=%u，默认尺寸 1120×740（超出工作区时收缩），最小尺寸 1000×660",
                 (unsigned)(dpi != 0 ? dpi : 96));

    while (GetMessageW(&message, NULL, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (message.message == WM_QUIT)
        result = (int)message.wParam;

done:
    if (g_mutex != NULL)
        CloseHandle(g_mutex);
    return result;
}
