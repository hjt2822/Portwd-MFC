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
/* Keep the persisted ocean slot for the cool-toned workbench. */
#define PF_THEME_INITIAL PF_THEME_OCEAN
static pf_theme_kind g_theme_kind = PF_THEME_INITIAL;

/* One reusable back buffer. The shell repaints small regions on every hover
   step, so keeping a DC and bitmap around avoids per-paint GDI allocation.
   It only grows and belongs to the UI thread. */
static HDC g_buffer_dc;
static HBITMAP g_buffer_bitmap;
static int g_buffer_width;
static int g_buffer_height;

/* 功能：释放可复用的双缓冲设备上下文和位图，并清零缓存尺寸。 */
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

/* 功能：把深色/浅色模式及标题栏颜色应用到当前窗口（Win10 旧版属性自动回退）。 */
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

/* 功能：填充“林绿”主题的全部颜色令牌。 */
static void palette_forest(void)
{
    pf_theme_cur.bg = RGB(9, 13, 12);
    pf_theme_cur.bg_soft = RGB(12, 18, 16);
    pf_theme_cur.bg_input = RGB(10, 16, 14);
    pf_theme_cur.panel = RGB(16, 24, 21);
    pf_theme_cur.panel_hi = RGB(24, 36, 31);
    pf_theme_cur.panel_2 = RGB(19, 29, 26);
    pf_theme_cur.panel_3 = RGB(23, 35, 31);
    pf_theme_cur.panel_raised = RGB(21, 32, 28);
    pf_theme_cur.panel_hover = RGB(24, 37, 33);
    pf_theme_cur.line = RGB(33, 47, 42);
    pf_theme_cur.line_2 = RGB(52, 70, 63);
    pf_theme_cur.line_hover = RGB(72, 99, 88);
    pf_theme_cur.text = RGB(236, 245, 240);
    pf_theme_cur.muted = RGB(160, 180, 171);
    pf_theme_cur.faint = RGB(118, 140, 130);
    pf_theme_cur.table_head = RGB(140, 161, 151);
    pf_theme_cur.log_text = RGB(192, 208, 201);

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
    pf_theme_cur.danger_bg = RGB(42, 21, 21);
    pf_theme_cur.danger_border = RGB(97, 51, 51);
    pf_theme_cur.danger_text = RGB(255, 166, 166);
    pf_theme_cur.chip_bg = RGB(21, 30, 27);
    pf_theme_cur.chip_on_bg = RGB(30, 40, 24);
    pf_theme_cur.chip_on_line = RGB(90, 108, 62);
    pf_theme_cur.dot_off = RGB(72, 87, 80);
    pf_theme_cur.switch_on = RGB(40, 55, 36);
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

/* 功能：填充“海洋”主题的全部颜色令牌。 */
static void palette_ocean(void)
{
    pf_theme_cur.bg = RGB(15, 23, 42);
    pf_theme_cur.bg_soft = RGB(19, 29, 50);
    pf_theme_cur.bg_input = RGB(13, 20, 36);
    pf_theme_cur.panel = RGB(27, 35, 54);
    pf_theme_cur.panel_hi = RGB(36, 46, 68);
    pf_theme_cur.panel_2 = RGB(24, 32, 50);
    pf_theme_cur.panel_3 = RGB(33, 43, 64);
    pf_theme_cur.panel_raised = RGB(31, 41, 62);
    pf_theme_cur.panel_hover = RGB(40, 52, 76);
    pf_theme_cur.line = RGB(51, 65, 85);
    pf_theme_cur.line_2 = RGB(71, 85, 105);
    pf_theme_cur.line_hover = RGB(100, 116, 139);
    pf_theme_cur.text = RGB(248, 250, 252);
    pf_theme_cur.muted = RGB(148, 163, 184);
    pf_theme_cur.faint = RGB(118, 132, 152);
    pf_theme_cur.table_head = RGB(152, 168, 190);
    pf_theme_cur.log_text = RGB(203, 213, 225);

    /* The legacy lime tokens represent the primary action, not status. */
    pf_theme_cur.lime = RGB(98, 212, 231);
    pf_theme_cur.lime_hover = RGB(132, 228, 245);
    pf_theme_cur.lime_pressed = RGB(74, 186, 206);
    pf_theme_cur.lime_dim = RGB(48, 104, 120);
    pf_theme_cur.on_lime = RGB(8, 26, 34);
    pf_theme_cur.green = RGB(84, 224, 138);
    pf_theme_cur.amber = RGB(245, 201, 90);
    pf_theme_cur.red = RGB(248, 113, 113);
    pf_theme_cur.cyan = RGB(94, 234, 212);
    pf_theme_cur.blue = RGB(125, 180, 255);
    pf_theme_cur.danger_bg = RGB(40, 22, 28);
    pf_theme_cur.danger_border = RGB(90, 47, 58);
    pf_theme_cur.danger_text = RGB(255, 170, 180);
    pf_theme_cur.chip_bg = pf_theme_cur.panel_2;
    pf_theme_cur.chip_on_bg = RGB(30, 60, 72);
    pf_theme_cur.chip_on_line = RGB(70, 120, 132);
    pf_theme_cur.dot_off = RGB(105, 120, 140);
    pf_theme_cur.switch_on = RGB(38, 74, 84);
    pf_theme_cur.danger_hover = RGB(52, 28, 34);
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

/* 功能：填充“云白”浅色主题的全部颜色令牌。 */
static void palette_light(void)
{
    pf_theme_cur.bg = RGB(241, 245, 249);
    pf_theme_cur.bg_soft = RGB(248, 250, 252);
    pf_theme_cur.bg_input = RGB(255, 255, 255);
    pf_theme_cur.panel = RGB(255, 255, 255);
    pf_theme_cur.panel_hi = RGB(255, 255, 255);
    pf_theme_cur.panel_2 = RGB(246, 249, 252);
    pf_theme_cur.panel_3 = RGB(237, 242, 248);
    pf_theme_cur.panel_raised = RGB(255, 255, 255);
    pf_theme_cur.panel_hover = RGB(235, 241, 247);
    pf_theme_cur.line = RGB(226, 232, 240);
    pf_theme_cur.line_2 = RGB(203, 213, 225);
    pf_theme_cur.line_hover = RGB(148, 163, 184);
    pf_theme_cur.text = RGB(15, 23, 42);
    pf_theme_cur.muted = RGB(71, 85, 105);
    pf_theme_cur.faint = RGB(100, 116, 139);
    pf_theme_cur.table_head = RGB(71, 85, 105);
    pf_theme_cur.log_text = RGB(37, 50, 66);

    pf_theme_cur.lime = RGB(14, 116, 144);
    pf_theme_cur.lime_hover = RGB(17, 128, 155);
    pf_theme_cur.lime_pressed = RGB(10, 98, 121);
    pf_theme_cur.lime_dim = RGB(110, 170, 185);
    pf_theme_cur.on_lime = RGB(255, 255, 255);
    pf_theme_cur.green = RGB(17, 113, 69);
    pf_theme_cur.amber = RGB(138, 88, 10);
    pf_theme_cur.red = RGB(184, 47, 47);
    pf_theme_cur.cyan = pf_theme_cur.lime;
    pf_theme_cur.blue = RGB(44, 102, 210);
    pf_theme_cur.danger_bg = RGB(253, 236, 236);
    pf_theme_cur.danger_border = RGB(230, 180, 180);
    pf_theme_cur.danger_text = RGB(176, 34, 34);
    pf_theme_cur.chip_bg = RGB(240, 245, 250);
    pf_theme_cur.chip_on_bg = RGB(224, 242, 246);
    pf_theme_cur.chip_on_line = RGB(110, 170, 185);
    pf_theme_cur.dot_off = RGB(158, 174, 188);
    pf_theme_cur.switch_on = RGB(204, 231, 238);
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

/* 功能：按主题种类分派到对应调色板，未知值使用林绿主题。 */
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

/* 功能：按逻辑像素、字重和字体名创建已按 DPI 缩放的 GDI 字体。 */
static HFONT make_font(int logical_px, int weight, const wchar_t *face)
{
    int height = -MulDiv(logical_px, (int)pf_theme_cur.dpi, 96);

    return CreateFontW(height, 0, 0, 0, weight, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
}

/* 功能：销毁旧字体并重新创建整套界面字体，同时计算圆角半径。 */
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
    DeleteObject(pf_theme_cur.head_sm);
    DeleteObject(pf_theme_cur.connection_label);
    DeleteObject(pf_theme_cur.connection_input);
    DeleteObject(pf_theme_cur.connection_option);

    pf_theme_cur.body = make_font(15, FW_NORMAL, L"Microsoft YaHei UI");
    pf_theme_cur.body_sm = make_font(14, FW_NORMAL, L"Microsoft YaHei UI");
    pf_theme_cur.body_semi = make_font(15, FW_SEMIBOLD, L"Microsoft YaHei UI");
    pf_theme_cur.display = make_font(20, FW_SEMIBOLD, L"Microsoft YaHei UI");
    /* Metrics use the mono face for tabular digits, so live counters such as
       "0 B/s" and "00:00:00" do not jitter as values change. */
    pf_theme_cur.stat = make_font(20, FW_SEMIBOLD, L"Cascadia Mono");
    pf_theme_cur.stat_sm = make_font(15, FW_SEMIBOLD, L"Cascadia Mono");
    pf_theme_cur.mono = make_font(13, FW_NORMAL, L"Cascadia Mono");
    pf_theme_cur.mono_small = make_font(12, FW_NORMAL, L"Cascadia Mono");
    pf_theme_cur.mono_semi = make_font(13, FW_SEMIBOLD, L"Cascadia Mono");
    pf_theme_cur.head_sm = make_font(12, FW_SEMIBOLD, L"Microsoft YaHei UI");
    pf_theme_cur.connection_label = make_font(13, FW_SEMIBOLD, L"Microsoft YaHei UI");
    pf_theme_cur.connection_input = make_font(15, FW_NORMAL, L"Microsoft YaHei UI");
    pf_theme_cur.connection_option = make_font(13, FW_SEMIBOLD, L"Microsoft YaHei UI");
    if (pf_theme_cur.display == NULL)
        pf_theme_cur.display = make_font(18, FW_SEMIBOLD, L"Segoe UI");
    if (pf_theme_cur.stat == NULL)
        pf_theme_cur.stat = make_font(20, FW_SEMIBOLD, L"Segoe UI");

    pf_theme_cur.radius_card = pf_ui_px(8);
    pf_theme_cur.radius_button = pf_ui_px(4);
    pf_theme_cur.radius_chip = pf_ui_px(6);
}

/* 功能：初始化主题系统：读取窗口 DPI、应用默认调色板/边框并创建字体。 */
int pf_theme_init(HWND window)
{
    memset(&pf_theme_cur, 0, sizeof(pf_theme_cur));
    pf_theme_cur.dpi = GetDpiForWindow(window);
    if (pf_theme_cur.dpi == 0)
        pf_theme_cur.dpi = 96;

    g_theme_window = window;
    g_theme_kind = PF_THEME_INITIAL;
    paint_palette(g_theme_kind);
    apply_frame(g_theme_kind);

    create_fonts();
    return pf_theme_cur.body != NULL ? 0 : -1;
}

/* 功能：切换主题调色板并重新应用窗口边框；返回主题是否发生变化。 */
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

/* 功能：返回当前主题种类。 */
pf_theme_kind pf_theme_kind_cur(void)
{
    return g_theme_kind;
}

/* 功能：返回主题的本地化显示名称。 */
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

/* 功能：更新主题 DPI 并重建字体；DPI 未变化时返回 0，变化返回 1。 */
int pf_theme_set_dpi(UINT dpi)
{
    if (dpi == 0 || dpi == pf_theme_cur.dpi)
        return 0;
    pf_theme_cur.dpi = dpi;
    create_fonts();
    return 1;
}

/* 功能：返回当前 DPI，未初始化时按 96 处理。 */
UINT pf_theme_dpi(void)
{
    return pf_theme_cur.dpi == 0 ? 96 : pf_theme_cur.dpi;
}

/* 功能：把 96 DPI 下的逻辑像素换算为当前 DPI 的物理像素。 */
int pf_ui_px(int logical)
{
    return MulDiv(logical, (int)pf_theme_dpi(), 96);
}

/* 功能：释放双缓冲缓存和全部字体，并清零主题状态。 */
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
    DeleteObject(pf_theme_cur.head_sm);
    DeleteObject(pf_theme_cur.connection_label);
    DeleteObject(pf_theme_cur.connection_input);
    DeleteObject(pf_theme_cur.connection_option);
    memset(&pf_theme_cur, 0, sizeof(pf_theme_cur));
    g_theme_window = NULL;
}

/* 功能：用指定颜色填充矩形区域。 */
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

/* 功能：用指定颜色绘制 1 像素矩形边框。 */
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

/* 功能：用指定颜色绘制一条 1 像素直线。 */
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

/* 功能：绘制圆角矩形，可分别指定填充色和边框色（PF_COLOR_NONE 表示透明）。 */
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
    /* GDI takes the corner ellipse's diameter, not its radius. */
    RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, radius * 2, radius * 2);
    SelectObject(dc, old_pen);
    SelectObject(dc, old_brush);
    DeleteObject(pen);
    DeleteObject(brush);
}

/* 功能：绘制面板底色、边框和顶部高光条。 */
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

/* 功能：绘制圆角卡片，raised 控制是否使用抬升底色和更亮的边框。 */
void pf_ui_card(HDC dc, RECT rc, int raised)
{
    COLORREF fill = raised ? pf_theme_cur.panel_raised : pf_theme_cur.panel;
    COLORREF border = raised ? pf_theme_cur.line_2 : pf_theme_cur.line;
    RECT hi;
    int inset = pf_theme_cur.radius_card + pf_ui_px(2);

    pf_ui_round(dc, rc, pf_theme_cur.radius_card, fill, border);
    hi = rc;
    hi.left += inset;
    hi.right -= inset;
    hi.top += 1;
    hi.bottom = hi.top + 1;
    if (hi.right > hi.left)
        pf_ui_fill(dc, &hi, pf_theme_cur.panel_hi);
}

/* 功能：以指定字体、颜色和格式在矩形内绘制文本（透明背景）。 */
void pf_ui_text(HDC dc, HFONT font, COLORREF color, const wchar_t *text,
                RECT rc, UINT format)
{
    HGDIOBJ old = SelectObject(dc, font);

    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, text, -1, &rc, format);
    SelectObject(dc, old);
}

/* 功能：准备可复用的双缓冲 DC/位图，填充背景并输出绘制上下文；区域非法时返回 0。 */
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

/* 功能：把双缓冲内容一次性拷贝到目标 DC，并恢复/清理缓冲状态。 */
void pf_ui_buffer_end(pf_ui_buffer *buffer, const RECT *area)
{
    if (buffer->dc == NULL)
        return;
    BitBlt(buffer->target, area->left, area->top, buffer->width,
           buffer->height, buffer->dc, 0, 0, SRCCOPY);
    SelectObject(buffer->dc, buffer->old_bitmap);
    memset(buffer, 0, sizeof(*buffer));
}
