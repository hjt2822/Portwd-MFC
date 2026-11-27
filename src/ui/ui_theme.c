#include "ui_theme.h"

#include <dwmapi.h>
#include <string.h>

/* DWMWA_USE_IMMERSIVE_DARK_MODE is 20 on Windows 10 20H1+, 19 before.
   Caption/text colours are Windows 11 only; they fail harmlessly on 10. */
#define PF_DWMWA_DARK_MODE 20
#define PF_DWMWA_DARK_MODE_OLD 19
#define PF_DWMWA_CAPTION_COLOR 35
#define PF_DWMWA_TEXT_COLOR 36

pf_theme pf_theme_cur;

static HWND g_theme_window;
static pf_theme_kind g_theme_kind = PF_THEME_LIGHT;

/* One reusable back buffer. The shell repaints small regions on every hover
   step, so keeping a DC and bitmap around avoids per-paint GDI allocation.
   It only grows and belongs to the UI thread. */
static HDC g_buffer_dc;
static HBITMAP g_buffer_bitmap;
static int g_buffer_width;
static int g_buffer_height;

static void release_buffer_cache(void)
{
    if (g_buffer_bitmap != NULL)
        DeleteObject(g_buffer_bitmap);
    if (g_buffer_dc != NULL)
        DeleteDC(g_buffer_dc);
    g_buffer_bitmap = NULL;
    g_buffer_dc = NULL;
    g_buffer_width = 0;
    g_buffer_height = 0;
}

static void apply_frame(pf_theme_kind kind)
{
    DWORD dark = (kind == PF_THEME_LIGHT) ? 0 : 1;
    COLORREF caption;
    COLORREF text;

    if (g_theme_window == NULL)
        return;
    caption = pf_theme_cur.bg;
    text = pf_theme_cur.text;
    if (FAILED(DwmSetWindowAttribute(g_theme_window, PF_DWMWA_DARK_MODE,
                                     &dark, sizeof(dark))))
        DwmSetWindowAttribute(g_theme_window, PF_DWMWA_DARK_MODE_OLD, &dark,
                              sizeof(dark));
    DwmSetWindowAttribute(g_theme_window, PF_DWMWA_CAPTION_COLOR, &caption,
                          sizeof(caption));
    DwmSetWindowAttribute(g_theme_window, PF_DWMWA_TEXT_COLOR, &text,
                          sizeof(text));
}

/* ------------------------------------------------------------------ */
/* palettes                                                           */
/* Only colours are set here; fonts, DPI and metrics stay untouched so */
/* a theme switch never relayouts the window.                          */
/* ------------------------------------------------------------------ */

static void palette_forest(void)
{
    pf_theme_cur.bg = RGB(8, 11, 10);
    pf_theme_cur.bg_soft = RGB(11, 16, 14);
    pf_theme_cur.bg_input = RGB(10, 16, 14);
    pf_theme_cur.panel = RGB(13, 20, 18);
    pf_theme_cur.panel_hi = RGB(20, 29, 26);
    pf_theme_cur.panel_2 = RGB(16, 25, 23);
    pf_theme_cur.panel_3 = RGB(19, 30, 26);
    pf_theme_cur.panel_hover = RGB(19, 31, 27);
    pf_theme_cur.line = RGB(30, 42, 38);
    pf_theme_cur.line_2 = RGB(43, 59, 53);
    pf_theme_cur.line_hover = RGB(58, 81, 72);
    pf_theme_cur.text = RGB(232, 241, 236);
    pf_theme_cur.muted = RGB(147, 167, 159);
    pf_theme_cur.faint = RGB(100, 122, 114);
    pf_theme_cur.table_head = RGB(124, 144, 136);
    pf_theme_cur.log_text = RGB(185, 201, 195);

    pf_theme_cur.lime = RGB(201, 244, 94);
    pf_theme_cur.lime_hover = RGB(214, 255, 117);
    pf_theme_cur.lime_pressed = RGB(179, 220, 74);
    pf_theme_cur.lime_dim = RGB(77, 96, 44);
    pf_theme_cur.on_lime = RGB(17, 26, 11);
    pf_theme_cur.green = RGB(84, 224, 138);
    pf_theme_cur.amber = RGB(241, 196, 83);
    pf_theme_cur.red = RGB(255, 110, 110);
    pf_theme_cur.cyan = RGB(102, 224, 200);
    pf_theme_cur.blue = RGB(127, 182, 255);
    pf_theme_cur.danger_bg = RGB(38, 19, 19);
    pf_theme_cur.danger_border = RGB(89, 46, 46);
    pf_theme_cur.danger_text = RGB(255, 166, 166);
    pf_theme_cur.chip_bg = RGB(18, 26, 23);
    pf_theme_cur.chip_on_bg = RGB(30, 40, 24);
    pf_theme_cur.chip_on_line = RGB(80, 96, 54);
    pf_theme_cur.dot_off = RGB(61, 74, 68);
    pf_theme_cur.switch_on = RGB(35, 48, 31);
    pf_theme_cur.danger_hover = RGB(51, 24, 24);
    pf_theme_cur.badge_on_bg = RGB(14, 26, 18);
    pf_theme_cur.badge_on_line = RGB(42, 74, 53);
    pf_theme_cur.badge_on_text = RGB(166, 240, 189);
    pf_theme_cur.badge_busy_bg = RGB(26, 23, 16);
    pf_theme_cur.badge_busy_line = RGB(74, 64, 40);
    pf_theme_cur.badge_busy_text = RGB(243, 209, 139);
    pf_theme_cur.badge_error_bg = RGB(30, 17, 17);
    pf_theme_cur.badge_error_line = RGB(86, 40, 40);
    pf_theme_cur.badge_error_text = RGB(247, 174, 174);
}

static void palette_ocean(void)
{
    pf_theme_cur.bg = RGB(7, 11, 18);
    pf_theme_cur.bg_soft = RGB(10, 16, 26);
    pf_theme_cur.bg_input = RGB(9, 15, 24);
    pf_theme_cur.panel = RGB(12, 20, 32);
    pf_theme_cur.panel_hi = RGB(22, 34, 50);
    pf_theme_cur.panel_2 = RGB(15, 25, 39);
    pf_theme_cur.panel_3 = RGB(18, 31, 47);
    pf_theme_cur.panel_hover = RGB(20, 34, 51);
    pf_theme_cur.line = RGB(26, 42, 62);
    pf_theme_cur.line_2 = RGB(38, 58, 84);
    pf_theme_cur.line_hover = RGB(52, 82, 116);
    pf_theme_cur.text = RGB(230, 240, 250);
    pf_theme_cur.muted = RGB(146, 168, 194);
    pf_theme_cur.faint = RGB(99, 122, 150);
    pf_theme_cur.table_head = RGB(126, 150, 180);
    pf_theme_cur.log_text = RGB(184, 202, 222);

    pf_theme_cur.lime = RGB(86, 196, 255);
    pf_theme_cur.lime_hover = RGB(120, 214, 255);
    pf_theme_cur.lime_pressed = RGB(62, 170, 230);
    pf_theme_cur.lime_dim = RGB(38, 74, 104);
    pf_theme_cur.on_lime = RGB(6, 22, 36);
    pf_theme_cur.green = RGB(84, 224, 138);
    pf_theme_cur.amber = RGB(241, 196, 83);
    pf_theme_cur.red = RGB(255, 110, 110);
    pf_theme_cur.cyan = RGB(102, 224, 200);
    pf_theme_cur.blue = RGB(127, 182, 255);
    pf_theme_cur.danger_bg = RGB(34, 20, 26);
    pf_theme_cur.danger_border = RGB(82, 44, 54);
    pf_theme_cur.danger_text = RGB(255, 166, 176);
    pf_theme_cur.chip_bg = RGB(16, 27, 42);
    pf_theme_cur.chip_on_bg = RGB(22, 42, 62);
    pf_theme_cur.chip_on_line = RGB(52, 92, 128);
    pf_theme_cur.dot_off = RGB(56, 72, 94);
    pf_theme_cur.switch_on = RGB(28, 44, 62);
    pf_theme_cur.danger_hover = RGB(48, 26, 32);
    pf_theme_cur.badge_on_bg = RGB(14, 26, 18);
    pf_theme_cur.badge_on_line = RGB(42, 74, 53);
    pf_theme_cur.badge_on_text = RGB(166, 240, 189);
    pf_theme_cur.badge_busy_bg = RGB(26, 23, 16);
    pf_theme_cur.badge_busy_line = RGB(74, 64, 40);
    pf_theme_cur.badge_busy_text = RGB(243, 209, 139);
    pf_theme_cur.badge_error_bg = RGB(30, 17, 17);
    pf_theme_cur.badge_error_line = RGB(86, 40, 40);
    pf_theme_cur.badge_error_text = RGB(247, 174, 174);
}

static void palette_light(void)
{
    pf_theme_cur.bg = RGB(240, 243, 246);
    pf_theme_cur.bg_soft = RGB(247, 249, 252);
    pf_theme_cur.bg_input = RGB(255, 255, 255);
    pf_theme_cur.panel = RGB(252, 253, 255);
    pf_theme_cur.panel_hi = RGB(255, 255, 255);
    pf_theme_cur.panel_2 = RGB(246, 248, 251);
    pf_theme_cur.panel_3 = RGB(238, 243, 248);
    pf_theme_cur.panel_hover = RGB(236, 242, 249);
    pf_theme_cur.line = RGB(217, 225, 234);
    pf_theme_cur.line_2 = RGB(198, 209, 222);
    pf_theme_cur.line_hover = RGB(168, 182, 200);
    pf_theme_cur.text = RGB(28, 36, 46);
    pf_theme_cur.muted = RGB(86, 100, 116);
    pf_theme_cur.faint = RGB(128, 142, 158);
    pf_theme_cur.table_head = RGB(104, 118, 134);
    pf_theme_cur.log_text = RGB(50, 62, 76);

    pf_theme_cur.lime = RGB(46, 132, 74);
    pf_theme_cur.lime_hover = RGB(60, 152, 88);
    pf_theme_cur.lime_pressed = RGB(38, 112, 62);
    pf_theme_cur.lime_dim = RGB(148, 192, 162);
    pf_theme_cur.on_lime = RGB(255, 255, 255);
    pf_theme_cur.green = RGB(18, 144, 84);
    pf_theme_cur.amber = RGB(196, 130, 12);
    pf_theme_cur.red = RGB(206, 54, 54);
    pf_theme_cur.cyan = RGB(20, 134, 152);
    pf_theme_cur.blue = RGB(44, 102, 210);
    pf_theme_cur.danger_bg = RGB(253, 236, 236);
    pf_theme_cur.danger_border = RGB(230, 180, 180);
    pf_theme_cur.danger_text = RGB(176, 34, 34);
    pf_theme_cur.chip_bg = RGB(238, 243, 248);
    pf_theme_cur.chip_on_bg = RGB(230, 242, 233);
    pf_theme_cur.chip_on_line = RGB(140, 186, 152);
    pf_theme_cur.dot_off = RGB(176, 186, 196);
    pf_theme_cur.switch_on = RGB(212, 232, 218);
    pf_theme_cur.danger_hover = RGB(250, 222, 222);
    pf_theme_cur.badge_on_bg = RGB(226, 244, 232);
    pf_theme_cur.badge_on_line = RGB(150, 203, 168);
    pf_theme_cur.badge_on_text = RGB(20, 108, 60);
    pf_theme_cur.badge_busy_bg = RGB(252, 244, 224);
    pf_theme_cur.badge_busy_line = RGB(226, 200, 140);
    pf_theme_cur.badge_busy_text = RGB(138, 92, 10);
    pf_theme_cur.badge_error_bg = RGB(252, 236, 236);
    pf_theme_cur.badge_error_line = RGB(230, 180, 180);
    pf_theme_cur.badge_error_text = RGB(174, 38, 38);
}

static void paint_palette(pf_theme_kind kind)
{
    switch (kind) {
    case PF_THEME_OCEAN:
        palette_ocean();
        break;
    case PF_THEME_LIGHT:
        palette_light();
        break;
    default:
        palette_forest();
        break;
    }
}

static HFONT make_font(int logical_px, int weight, const wchar_t *face)
{
    int height = -MulDiv(logical_px, (int)pf_theme_cur.dpi, 96);

    return CreateFontW(height, 0, 0, 0, weight, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
}

static void create_fonts(void)
{
    DeleteObject(pf_theme_cur.body);
    DeleteObject(pf_theme_cur.body_sm);
    DeleteObject(pf_theme_cur.body_semi);
    DeleteObject(pf_theme_cur.display);
    DeleteObject(pf_theme_cur.stat);
    DeleteObject(pf_theme_cur.stat_sm);
    DeleteObject(pf_theme_cur.mono);
    DeleteObject(pf_theme_cur.mono_small);
    DeleteObject(pf_theme_cur.mono_semi);
    DeleteObject(pf_theme_cur.connection_label);
    DeleteObject(pf_theme_cur.connection_input);
    DeleteObject(pf_theme_cur.connection_option);

    pf_theme_cur.body = make_font(12, FW_NORMAL, L"Segoe UI");
    pf_theme_cur.body_sm = make_font(12, FW_NORMAL, L"Segoe UI");
    pf_theme_cur.body_semi = make_font(12, FW_SEMIBOLD, L"Segoe UI");
    pf_theme_cur.display = make_font(12, FW_SEMIBOLD, L"Microsoft YaHei UI");
    pf_theme_cur.stat = make_font(12, FW_SEMIBOLD, L"Bahnschrift");
    pf_theme_cur.stat_sm = make_font(12, FW_SEMIBOLD, L"Bahnschrift");
    pf_theme_cur.mono = make_font(12, FW_NORMAL, L"Cascadia Mono");
    pf_theme_cur.mono_small = make_font(12, FW_NORMAL, L"Cascadia Mono");
    pf_theme_cur.mono_semi = make_font(12, FW_SEMIBOLD, L"Cascadia Mono");
    pf_theme_cur.connection_label = make_font(12, FW_SEMIBOLD, L"Segoe UI");
    pf_theme_cur.connection_input = make_font(12, FW_NORMAL, L"Segoe UI");
    pf_theme_cur.connection_option = make_font(12, FW_SEMIBOLD, L"Segoe UI");
    if (pf_theme_cur.display == NULL)
        pf_theme_cur.display = make_font(12, FW_SEMIBOLD, L"Microsoft YaHei UI");
    if (pf_theme_cur.stat == NULL)
        pf_theme_cur.stat = make_font(12, FW_SEMIBOLD, L"Bahnschrift");

    pf_theme_cur.radius_card = pf_ui_px(10);
    pf_theme_cur.radius_button = pf_ui_px(6);
    pf_theme_cur.radius_chip = pf_ui_px(3);
}

int pf_theme_init(HWND window)
{
    memset(&pf_theme_cur, 0, sizeof(pf_theme_cur));
    pf_theme_cur.dpi = GetDpiForWindow(window);
    if (pf_theme_cur.dpi == 0)
        pf_theme_cur.dpi = 96;

    g_theme_window = window;
    g_theme_kind = PF_THEME_LIGHT;
    palette_light();
    apply_frame(PF_THEME_LIGHT);

    create_fonts();
    return pf_theme_cur.body != NULL ? 0 : -1;
}

int pf_theme_apply(pf_theme_kind kind)
{
    int changed;

    if ((int)kind < (int)PF_THEME_FOREST ||
        (int)kind > (int)PF_THEME_LIGHT)
        kind = PF_THEME_FOREST;
    changed = kind != g_theme_kind;
    if (changed) {
        g_theme_kind = kind;
        paint_palette(kind);
    }
    /* Also re-run when the theme is unchanged: the first paint happens after
       the window is shown, which is what makes DWM honour the frame colours. */
    apply_frame(kind);
    return changed;
}

pf_theme_kind pf_theme_kind_cur(void)
{
    return g_theme_kind;
}

const wchar_t *pf_theme_label(pf_theme_kind kind)
{
    switch (kind) {
    case PF_THEME_OCEAN:
        return L"海洋";
    case PF_THEME_LIGHT:
        return L"云白";
    default:
        return L"林绿";
    }
}

int pf_theme_set_dpi(UINT dpi)
{
    if (dpi == 0 || dpi == pf_theme_cur.dpi)
        return 0;
    pf_theme_cur.dpi = dpi;
    create_fonts();
    return 1;
}

UINT pf_theme_dpi(void)
{
    return pf_theme_cur.dpi == 0 ? 96 : pf_theme_cur.dpi;
}

int pf_ui_px(int logical)
{
    return MulDiv(logical, (int)pf_theme_dpi(), 96);
}

void pf_theme_shutdown(void)
{
    release_buffer_cache();
    DeleteObject(pf_theme_cur.body);
    DeleteObject(pf_theme_cur.body_sm);
    DeleteObject(pf_theme_cur.body_semi);
    DeleteObject(pf_theme_cur.display);
    DeleteObject(pf_theme_cur.stat);
    DeleteObject(pf_theme_cur.stat_sm);
    DeleteObject(pf_theme_cur.mono);
    DeleteObject(pf_theme_cur.mono_small);
    DeleteObject(pf_theme_cur.mono_semi);
    DeleteObject(pf_theme_cur.connection_label);
    DeleteObject(pf_theme_cur.connection_input);
    DeleteObject(pf_theme_cur.connection_option);
    memset(&pf_theme_cur, 0, sizeof(pf_theme_cur));
    g_theme_window = NULL;
}

void pf_ui_fill(HDC dc, const RECT *rc, COLORREF color)
{
    HBRUSH brush = CreateSolidBrush(color);
    HGDIOBJ old;

    if (brush == NULL)
        return;
    old = SelectObject(dc, brush);
    FillRect(dc, rc, brush);
    SelectObject(dc, old);
    DeleteObject(brush);
}

void pf_ui_frame(HDC dc, const RECT *rc, COLORREF color)
{
    HBRUSH brush = CreateSolidBrush(color);
    HGDIOBJ old;

    if (brush == NULL)
        return;
    old = SelectObject(dc, brush);
    FrameRect(dc, rc, brush);
    SelectObject(dc, old);
    DeleteObject(brush);
}

void pf_ui_line(HDC dc, int x1, int y1, int x2, int y2, COLORREF color)
{
    HPEN pen = CreatePen(PS_SOLID, 1, color);
    HGDIOBJ old;

    if (pen == NULL)
        return;
    old = SelectObject(dc, pen);
    MoveToEx(dc, x1, y1, NULL);
    LineTo(dc, x2, y2);
    SelectObject(dc, old);
    DeleteObject(pen);
}

void pf_ui_round(HDC dc, RECT rc, int radius, COLORREF fill, COLORREF border)
{
    HBRUSH brush = NULL;
    HPEN pen = NULL;
    HGDIOBJ old_brush;
    HGDIOBJ old_pen;

    if (fill != PF_COLOR_NONE) {
        brush = CreateSolidBrush(fill);
        old_brush = SelectObject(dc, brush);
    } else {
        old_brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    }
    if (border != PF_COLOR_NONE) {
        pen = CreatePen(PS_SOLID, 1, border);
        old_pen = SelectObject(dc, pen);
    } else {
        old_pen = SelectObject(dc, GetStockObject(NULL_PEN));
    }
    RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, radius, radius);
    SelectObject(dc, old_pen);
    SelectObject(dc, old_brush);
    DeleteObject(pen);
    DeleteObject(brush);
}

void pf_ui_panel(HDC dc, RECT rc)
{
    RECT hi;

    pf_ui_fill(dc, &rc, pf_theme_cur.panel);
    pf_ui_frame(dc, &rc, pf_theme_cur.line);
    hi = rc;
    hi.left += 1;
    hi.right -= 1;
    hi.bottom = hi.top + pf_ui_px(2);
    pf_ui_fill(dc, &hi, pf_theme_cur.panel_hi);
}

void pf_ui_text(HDC dc, HFONT font, COLORREF color, const wchar_t *text,
                RECT rc, UINT format)
{
    HGDIOBJ old = SelectObject(dc, font);

    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, text, -1, &rc, format);
    SelectObject(dc, old);
}

int pf_ui_buffer_begin(HDC target, const RECT *area, COLORREF background,
                       pf_ui_buffer *buffer)
{
    HBRUSH brush;

    memset(buffer, 0, sizeof(*buffer));
    buffer->width = area->right - area->left;
    buffer->height = area->bottom - area->top;
    if (buffer->width <= 0 || buffer->height <= 0)
        return 0;
    buffer->target = target;
    if (g_buffer_dc == NULL) {
        g_buffer_dc = CreateCompatibleDC(target);
        if (g_buffer_dc == NULL)
            return 0;
    }
    if (g_buffer_bitmap == NULL || g_buffer_width < buffer->width ||
        g_buffer_height < buffer->height) {
        int width = buffer->width > g_buffer_width ? buffer->width
                                                   : g_buffer_width;
        int height = buffer->height > g_buffer_height ? buffer->height
                                                      : g_buffer_height;
        HBITMAP bitmap = CreateCompatibleBitmap(target, width, height);

        if (bitmap == NULL)
            return 0;
        if (g_buffer_bitmap != NULL)
            DeleteObject(g_buffer_bitmap);
        g_buffer_bitmap = bitmap;
        g_buffer_width = width;
        g_buffer_height = height;
    }
    buffer->dc = g_buffer_dc;
    buffer->bitmap = g_buffer_bitmap;
    buffer->old_bitmap = SelectObject(buffer->dc, g_buffer_bitmap);
    SetBkMode(buffer->dc, TRANSPARENT);
    brush = CreateSolidBrush(background);
    if (brush != NULL) {
        RECT local = {0, 0, buffer->width, buffer->height};
        FillRect(buffer->dc, &local, brush);
        DeleteObject(brush);
    }
    return 1;
}

void pf_ui_buffer_end(pf_ui_buffer *buffer, const RECT *area)
{
    if (buffer->dc == NULL)
        return;
    BitBlt(buffer->target, area->left, area->top, buffer->width,
           buffer->height, buffer->dc, 0, 0, SRCCOPY);
    SelectObject(buffer->dc, buffer->old_bitmap);
    memset(buffer, 0, sizeof(*buffer));
}
