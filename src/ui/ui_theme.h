#ifndef PF_UI_THEME_H
#define PF_UI_THEME_H

#include <windows.h>

/* Selectable colour schemes. The value is persisted in cfg.ini as Theme. */
typedef enum {
    PF_THEME_FOREST = 0,
    PF_THEME_OCEAN = 1,
    PF_THEME_LIGHT = 2
} pf_theme_kind;

/* Colour, font and metric tokens for the Win32 shell. Values mirror the
   design tokens of the original UI prototype; drawing code must not hard-code
   colours. All sizes are logical pixels at 96 DPI and go through pf_ui_px(). */
typedef struct {
    UINT dpi;

    COLORREF bg;
    COLORREF bg_soft;
    COLORREF bg_input;
    COLORREF panel;
    COLORREF panel_hi;
    COLORREF panel_2;
    COLORREF panel_3;
    COLORREF panel_raised;
    COLORREF panel_hover;
    COLORREF line;
    COLORREF line_2;
    COLORREF line_hover;
    COLORREF text;
    COLORREF muted;
    COLORREF faint;
    COLORREF table_head;
    COLORREF log_text;

    COLORREF lime;
    COLORREF lime_hover;
    COLORREF lime_pressed;
    COLORREF lime_dim;
    COLORREF on_lime;
    COLORREF green;
    COLORREF amber;
    COLORREF red;
    COLORREF cyan;
    COLORREF blue;
    COLORREF danger_bg;
    COLORREF danger_border;
    COLORREF danger_text;
    COLORREF chip_bg;
    COLORREF chip_on_bg;
    COLORREF chip_on_line;
    COLORREF dot_off;
    COLORREF switch_on;
    COLORREF danger_hover;
    COLORREF badge_on_bg;
    COLORREF badge_on_line;
    COLORREF badge_on_text;
    COLORREF badge_busy_bg;
    COLORREF badge_busy_line;
    COLORREF badge_busy_text;
    COLORREF badge_error_bg;
    COLORREF badge_error_line;
    COLORREF badge_error_text;

    int radius_card;
    int radius_button;
    int radius_chip;

    HFONT body;
    HFONT body_sm;
    HFONT body_semi;
    HFONT display;
    HFONT stat;
    HFONT stat_sm;
    HFONT mono;
    HFONT mono_small;
    HFONT mono_semi;
    /* Small Chinese label font for table headers; the mono faces have no CJK
       glyphs and fall back to an unrelated system face. */
    HFONT head_sm;
    HFONT connection_label;
    HFONT connection_input;
    HFONT connection_option;
} pf_theme;

extern pf_theme pf_theme_cur;

/* Creates tokens and fonts for the window DPI. 0 on success. */
int pf_theme_init(HWND window);
/* Swaps the colour palette in place; fonts, DPI and metrics keep their
   values. Also repaints the DWM title bar. Returns 1 when the theme changed. */
int pf_theme_apply(pf_theme_kind kind);
pf_theme_kind pf_theme_kind_cur(void);
/* Chinese label shown by the settings popup. */
const wchar_t *pf_theme_label(pf_theme_kind kind);
/* Rebuilds fonts when the DPI changed. Returns 1 when anything changed. */
int pf_theme_set_dpi(UINT dpi);
UINT pf_theme_dpi(void);
/* Logical pixel at 96 DPI -> physical pixels for the current DPI. */
int pf_ui_px(int logical);
void pf_theme_shutdown(void);

void pf_ui_fill(HDC dc, const RECT *rc, COLORREF color);
void pf_ui_frame(HDC dc, const RECT *rc, COLORREF color);
void pf_ui_line(HDC dc, int x1, int y1, int x2, int y2, COLORREF color);
void pf_ui_round(HDC dc, RECT rc, int radius, COLORREF fill, COLORREF border);
void pf_ui_panel(HDC dc, RECT rc);
/* Rounded card. `raised` switches to the elevated surface used by the focal
   card of a page; the corners keep whatever the pane painted underneath. */
void pf_ui_card(HDC dc, RECT rc, int raised);
void pf_ui_text(HDC dc, HFONT font, COLORREF color, const wchar_t *text,
                RECT rc, UINT format);

#define PF_COLOR_NONE ((COLORREF)CLR_INVALID)

/* Flicker-free painting: draw into a compatible bitmap and blit once. */
typedef struct {
    HDC target;
    HDC dc;
    HBITMAP bitmap;
    HGDIOBJ old_bitmap;
    int width;
    int height;
} pf_ui_buffer;

int pf_ui_buffer_begin(HDC target, const RECT *area, COLORREF background,
                       pf_ui_buffer *buffer);
void pf_ui_buffer_end(pf_ui_buffer *buffer, const RECT *area);

#endif /* PF_UI_THEME_H */
