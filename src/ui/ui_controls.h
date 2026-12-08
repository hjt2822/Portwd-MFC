#ifndef PF_UI_CONTROLS_H
#define PF_UI_CONTROLS_H

#include <windows.h>

/* Immediate-mode drawing primitives for the dark shell. They only render;
   hit testing and command routing are added by the phase that wires a
   control (P3 rail, P4 rule list). */
typedef enum {
    PF_BUTTON_PRIMARY,
    PF_BUTTON_SECONDARY,
    PF_BUTTON_GHOST,
    PF_BUTTON_OUTLINE,
    PF_BUTTON_TINY,
    PF_BUTTON_DANGER
} pf_button_kind;

typedef enum {
    PF_PART_NORMAL,
    PF_PART_HOVER,
    PF_PART_PRESSED,
    PF_PART_DISABLED
} pf_part_state;

typedef enum {
    PF_BADGE_IDLE,
    PF_BADGE_ON,
    PF_BADGE_BUSY,
    PF_BADGE_ERROR,
    PF_BADGE_GHOST
} pf_badge_kind;

/* 功能：绘制按钮（主/次/幽灵/描边/微型/危险六种样式，含交互状态）。 */
void pf_ui_button(HDC dc, RECT rc, const wchar_t *label, pf_button_kind kind,
                  pf_part_state state);
/* 功能：绘制带计数徽章的标签页，以及选中/悬停指示线。 */
void pf_ui_tab(HDC dc, RECT rc, const wchar_t *label, unsigned count,
               int selected, int hovered);
/* 功能：计算标签页所需宽度。 */
int pf_ui_tab_width(HDC dc, const wchar_t *label, unsigned count);
/* hovered is the hovered cell index, or -1 when no cell is hovered. */
void pf_ui_segment(HDC dc, RECT rc, const wchar_t *const *labels,
                   unsigned count, unsigned selected, int hovered);
/* 功能：绘制开关控件。 */
void pf_ui_switch(HDC dc, RECT rc, int on, int hovered);
/* 功能：绘制圆点+文字的状态徽章。 */
void pf_ui_badge(HDC dc, RECT rc, const wchar_t *label, pf_badge_kind kind);
/* 功能：绘制可选中/悬停的小标签块。 */
void pf_ui_chip(HDC dc, RECT rc, const wchar_t *label, int selected,
                int hovered);
/* 功能：绘制输入框（文本或占位提示，可显示聚焦状态）。 */
void pf_ui_input(HDC dc, RECT rc, const wchar_t *text,
                 const wchar_t *placeholder, int mono, int focused);
/* 功能：用指定字体测量文本宽度。 */
int pf_ui_text_width(HDC dc, HFONT font, const wchar_t *text);
/* 功能：绘制空状态的标题与副标题。 */
void pf_ui_empty(HDC dc, RECT rc, const wchar_t *title,
                 const wchar_t *subtitle);

#endif /* PF_UI_CONTROLS_H */
