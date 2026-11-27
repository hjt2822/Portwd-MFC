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

void pf_ui_button(HDC dc, RECT rc, const wchar_t *label, pf_button_kind kind,
                  pf_part_state state);
void pf_ui_tab(HDC dc, RECT rc, const wchar_t *label, unsigned count,
               int selected, int hovered);
int pf_ui_tab_width(HDC dc, const wchar_t *label, unsigned count);
/* hovered is the hovered cell index, or -1 when no cell is hovered. */
void pf_ui_segment(HDC dc, RECT rc, const wchar_t *const *labels,
                   unsigned count, unsigned selected, int hovered);
void pf_ui_switch(HDC dc, RECT rc, int on, int hovered);
void pf_ui_badge(HDC dc, RECT rc, const wchar_t *label, pf_badge_kind kind);
void pf_ui_chip(HDC dc, RECT rc, const wchar_t *label, int selected,
                int hovered);
void pf_ui_input(HDC dc, RECT rc, const wchar_t *text,
                 const wchar_t *placeholder, int mono, int focused);
int pf_ui_text_width(HDC dc, HFONT font, const wchar_t *text);
void pf_ui_empty(HDC dc, RECT rc, const wchar_t *title,
                 const wchar_t *subtitle);

#endif /* PF_UI_CONTROLS_H */
