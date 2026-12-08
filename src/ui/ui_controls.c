#include "ui_controls.h"

#include "ui_theme.h"

#include <stdio.h>
#include <wchar.h>

/* 功能：用指定字体测量文本宽度（物理像素），用于布局计算。 */
int pf_ui_text_width(HDC dc, HFONT font, const wchar_t *text)
{
    SIZE size;
    HGDIOBJ old = SelectObject(dc, font);

    GetTextExtentPoint32W(dc, text, (int)wcslen(text), &size);
    SelectObject(dc, old);
    return size.cx;
}

/* 功能：按 amount/255 的比例把 from 颜色混合向 to 颜色，返回混合后的颜色。 */
static COLORREF blend_color(COLORREF from, COLORREF to, int amount)
{
    int r = (GetRValue(from) * (255 - amount) + GetRValue(to) * amount) / 255;
    int g = (GetGValue(from) * (255 - amount) + GetGValue(to) * amount) / 255;
    int b = (GetBValue(from) * (255 - amount) + GetBValue(to) * amount) / 255;

    return RGB(r, g, b);
}

/* 功能：根据按钮种类和交互状态计算填充色、边框色和文字色。 */
static void button_colors(pf_button_kind kind, pf_part_state state,
                          COLORREF *fill, COLORREF *border, COLORREF *text)
{
    *fill = pf_theme_cur.panel;
    *text = pf_theme_cur.text;
    *border = PF_COLOR_NONE;

    switch (kind) {
    case PF_BUTTON_PRIMARY:
        *fill = pf_theme_cur.lime;
        *border = PF_COLOR_NONE;
        *text = pf_theme_cur.on_lime;
        if (state == PF_PART_HOVER) {
            *fill = pf_theme_cur.lime_hover;
        } else if (state == PF_PART_PRESSED) {
            *fill = pf_theme_cur.lime_pressed;
        } else if (state == PF_PART_DISABLED) {
            *fill = pf_theme_cur.bg_soft;
            *border = pf_theme_cur.line_2;
            *text = pf_theme_cur.muted;
        }
        break;
    case PF_BUTTON_SECONDARY:
        *fill = pf_theme_cur.panel_2;
        *border = pf_theme_cur.line_2;
        *text = pf_theme_cur.text;
        if (state == PF_PART_HOVER) {
            *fill = pf_theme_cur.panel_hover;
            *border = pf_theme_cur.line_hover;
        } else if (state == PF_PART_PRESSED) {
            *fill = pf_theme_cur.panel_3;
        } else if (state == PF_PART_DISABLED) {
            *text = pf_theme_cur.muted;
        }
        break;
    case PF_BUTTON_GHOST:
        *fill = PF_COLOR_NONE;
        *text = pf_theme_cur.muted;
        if (state == PF_PART_HOVER) {
            *fill = pf_theme_cur.panel_hover;
            *text = pf_theme_cur.text;
        } else if (state == PF_PART_PRESSED) {
            *fill = pf_theme_cur.panel_3;
            *text = pf_theme_cur.text;
        } else if (state == PF_PART_DISABLED) {
            *text = pf_theme_cur.faint;
        }
        break;
    case PF_BUTTON_OUTLINE:
        *fill = pf_theme_cur.bg_soft;
        *border = pf_theme_cur.line;
        *text = pf_theme_cur.muted;
        if (state == PF_PART_HOVER) {
            *fill = pf_theme_cur.panel_hover;
            *border = pf_theme_cur.line_hover;
            *text = pf_theme_cur.text;
        }
        break;
    case PF_BUTTON_TINY:
        *fill = PF_COLOR_NONE;
        *text = pf_theme_cur.muted;
        if (state == PF_PART_HOVER)
            *text = pf_theme_cur.text;
        break;
    case PF_BUTTON_DANGER:
        *fill = pf_theme_cur.danger_bg;
        *border = pf_theme_cur.danger_border;
        *text = pf_theme_cur.danger_text;
        if (state == PF_PART_HOVER)
            *fill = pf_theme_cur.danger_hover;
        break;
    }
    if (state == PF_PART_DISABLED && *fill != PF_COLOR_NONE)
        *fill = pf_theme_cur.bg_soft;
}

/* 功能：绘制按钮：圆角底色/边框、上下高光边和居中标签。 */
void pf_ui_button(HDC dc, RECT rc, const wchar_t *label, pf_button_kind kind,
                  pf_part_state state)
{
    COLORREF fill, border, text;
    int radius;

    button_colors(kind, state, &fill, &border, &text);
    radius = (kind == PF_BUTTON_TINY) ? pf_ui_px(3) : pf_theme_cur.radius_button;
    pf_ui_round(dc, rc, radius, fill, border);

    /* A one pixel light lip on top and a matching shade at the bottom read as
       a slightly raised control without adding gradients or shadows. */
    if (kind != PF_BUTTON_GHOST && kind != PF_BUTTON_TINY &&
        fill != PF_COLOR_NONE && state != PF_PART_DISABLED) {
        int primary = kind == PF_BUTTON_PRIMARY;
        int inset = radius + pf_ui_px(2);
        RECT edge = rc;

        edge.left += inset;
        edge.right -= inset;
        edge.top += 1;
        edge.bottom = edge.top + 1;
        if (edge.right > edge.left)
            pf_ui_fill(dc, &edge,
                       blend_color(fill, RGB(255, 255, 255),
                                   primary ? 60 : 24));
        edge = rc;
        edge.left += inset;
        edge.right -= inset;
        edge.bottom -= 1;
        edge.top = edge.bottom - 1;
        if (edge.right > edge.left)
            pf_ui_fill(dc, &edge,
                       blend_color(fill, RGB(0, 0, 0), primary ? 34 : 16));
    }

    rc.left += pf_ui_px(kind == PF_BUTTON_TINY ? 4 : 6);
    rc.right -= pf_ui_px(kind == PF_BUTTON_TINY ? 4 : 6);
    pf_ui_text(dc, pf_theme_cur.body_semi, text, label, rc,
               DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
               DT_NOPREFIX);
}

/* 功能：计算标签页宽度：左右内边距 + 标签文本 + 间距 + 计数徽章宽度。 */
int pf_ui_tab_width(HDC dc, const wchar_t *label, unsigned count)
{
    wchar_t counts[16];
    int chip_w;

    _snwprintf(counts, 16, L"%u", count);
    counts[15] = L'\0';
    chip_w = pf_ui_text_width(dc, pf_theme_cur.mono_small, counts) + pf_ui_px(10);
    return pf_ui_px(13) + pf_ui_text_width(dc, pf_theme_cur.body_semi, label) +
           pf_ui_px(7) + chip_w + pf_ui_px(13);
}

/* 功能：绘制标签页：标签文本、数量徽章以及选中/悬停时底部的指示线。 */
void pf_ui_tab(HDC dc, RECT rc, const wchar_t *label, unsigned count,
               int selected, int hovered)
{
    wchar_t counts[16];
    RECT label_rc;
    RECT chip;
    int x;
    int chip_w;
    int chip_h = pf_ui_px(16);

    _snwprintf(counts, 16, L"%u", count);
    counts[15] = L'\0';
    chip_w = pf_ui_text_width(dc, pf_theme_cur.mono_small, counts) + pf_ui_px(10);

    x = rc.left + pf_ui_px(13);
    label_rc = rc;
    label_rc.left = x;
    label_rc.right = x + pf_ui_text_width(dc, pf_theme_cur.body_semi, label);
    pf_ui_text(dc, pf_theme_cur.body_semi,
               selected || hovered ? pf_theme_cur.text : pf_theme_cur.muted,
               label, label_rc,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    chip.left = label_rc.right + pf_ui_px(7);
    chip.right = chip.left + chip_w;
    chip.top = (rc.top + rc.bottom) / 2 - chip_h / 2;
    chip.bottom = chip.top + chip_h;
    pf_ui_round(dc, chip, pf_theme_cur.radius_chip,
                selected ? pf_theme_cur.chip_on_bg
                         : (hovered ? pf_theme_cur.panel_hover
                                    : pf_theme_cur.chip_bg),
                selected ? pf_theme_cur.chip_on_line
                         : (hovered ? pf_theme_cur.line_hover
                                    : pf_theme_cur.line));
    pf_ui_text(dc, pf_theme_cur.mono_small,
               selected ? pf_theme_cur.lime
                        : (hovered ? pf_theme_cur.muted : pf_theme_cur.faint),
               counts, chip,
               DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    if (selected) {
        RECT line = rc;
        line.left += pf_ui_px(10);
        line.right -= pf_ui_px(10);
        line.top = rc.bottom - pf_ui_px(2);
        pf_ui_fill(dc, &line, pf_theme_cur.lime);
    } else if (hovered) {
        RECT line = rc;
        line.left += pf_ui_px(10);
        line.right -= pf_ui_px(10);
        line.top = rc.bottom - pf_ui_px(2);
        pf_ui_fill(dc, &line, pf_theme_cur.line_hover);
    }
}

/* 功能：绘制分段选择控件：外框内等分排列各选项，高亮当前选中和悬停项。 */
void pf_ui_segment(HDC dc, RECT rc, const wchar_t *const *labels,
                   unsigned count, unsigned selected, int hovered)
{
    RECT inner;
    int gap = pf_ui_px(2);
    int cell_w;
    int x;

    pf_ui_round(dc, rc, pf_theme_cur.radius_button, pf_theme_cur.bg_input,
                pf_theme_cur.line);
    inner = rc;
    inner.left += pf_ui_px(3);
    inner.top += pf_ui_px(3);
    inner.right -= pf_ui_px(3);
    inner.bottom -= pf_ui_px(3);
    if (count == 0)
        return;
    cell_w = (inner.right - inner.left - gap * (int)(count - 1)) / (int)count;
    x = inner.left;

    for (unsigned i = 0; i < count; i++) {
        RECT cell = inner;
        RECT text_rc;

        cell.left = x;
        cell.right = (i + 1 == count) ? inner.right : x + cell_w;
        if (i == selected)
            pf_ui_round(dc, cell, pf_ui_px(3), pf_theme_cur.panel_2,
                        pf_theme_cur.lime_dim);
        else if ((int)i == hovered)
            pf_ui_round(dc, cell, pf_ui_px(3), pf_theme_cur.panel_hover,
                        PF_COLOR_NONE);
        text_rc = cell;
        pf_ui_text(dc, pf_theme_cur.connection_option,
                   i == selected ? pf_theme_cur.lime
                                 : ((int)i == hovered ? pf_theme_cur.text
                                                      : pf_theme_cur.muted),
                   labels[i], text_rc,
                   DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        x = cell.right + gap;
    }
}

/* 功能：绘制开关：胶囊形轨道和可左右移动的圆点，on 控制圆点位置与颜色。 */
void pf_ui_switch(HDC dc, RECT rc, int on, int hovered)
{
    int h = rc.bottom - rc.top;
    int knob = h - pf_ui_px(4);
    RECT track = rc;
    RECT dot;

    pf_ui_round(dc, track, h / 2,
                on ? pf_theme_cur.switch_on
                   : (hovered ? pf_theme_cur.panel_hover : pf_theme_cur.panel_3),
                on ? (hovered ? pf_theme_cur.lime : pf_theme_cur.lime_dim)
                   : (hovered ? pf_theme_cur.line_hover : pf_theme_cur.line_2));
    dot.top = rc.top + pf_ui_px(2);
    dot.bottom = dot.top + knob;
    if (on)
        dot.left = rc.right - pf_ui_px(2) - knob;
    else
        dot.left = rc.left + pf_ui_px(2);
    dot.right = dot.left + knob;
    pf_ui_round(dc, dot, knob / 2,
                on ? pf_theme_cur.lime : pf_theme_cur.dot_off, PF_COLOR_NONE);
}

/* 功能：绘制状态徽章：圆角底色、左侧圆点指示和文本。 */
void pf_ui_badge(HDC dc, RECT rc, const wchar_t *label, pf_badge_kind kind)
{
    COLORREF fill = pf_theme_cur.bg_input;
    COLORREF border = pf_theme_cur.line;
    COLORREF text = pf_theme_cur.muted;
    COLORREF dot = pf_theme_cur.faint;
    RECT dot_rc;
    RECT text_rc;

    if (kind == PF_BADGE_ON) {
        fill = pf_theme_cur.badge_on_bg;
        border = pf_theme_cur.badge_on_line;
        text = pf_theme_cur.badge_on_text;
        dot = pf_theme_cur.green;
    } else if (kind == PF_BADGE_BUSY) {
        fill = pf_theme_cur.badge_busy_bg;
        border = pf_theme_cur.badge_busy_line;
        text = pf_theme_cur.badge_busy_text;
        dot = pf_theme_cur.amber;
    } else if (kind == PF_BADGE_ERROR) {
        fill = pf_theme_cur.badge_error_bg;
        border = pf_theme_cur.badge_error_line;
        text = pf_theme_cur.badge_error_text;
        dot = pf_theme_cur.red;
    } else if (kind == PF_BADGE_GHOST) {
        fill = pf_theme_cur.panel;
        text = pf_theme_cur.faint;
        dot = pf_theme_cur.faint;
    }

    pf_ui_round(dc, rc, pf_theme_cur.radius_chip, fill, border);
    dot_rc.left = rc.left + pf_ui_px(8);
    dot_rc.right = dot_rc.left + pf_ui_px(6);
    dot_rc.top = (rc.top + rc.bottom) / 2 - pf_ui_px(3);
    dot_rc.bottom = dot_rc.top + pf_ui_px(6);
    {
        HBRUSH brush = CreateSolidBrush(dot);
        HGDIOBJ old = SelectObject(dc, brush);
        Ellipse(dc, dot_rc.left, dot_rc.top, dot_rc.right, dot_rc.bottom);
        SelectObject(dc, old);
        DeleteObject(brush);
    }
    text_rc = rc;
    text_rc.left += pf_ui_px(20);
    text_rc.right -= pf_ui_px(7);
    pf_ui_text(dc, pf_theme_cur.body_sm, text, label, text_rc,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
               DT_NOPREFIX);
}

/* 功能：绘制小型标签块（chip），选中或悬停时改变底色和边框。 */
void pf_ui_chip(HDC dc, RECT rc, const wchar_t *label, int selected,
                int hovered)
{
    pf_ui_round(dc, rc, pf_theme_cur.radius_chip,
                selected ? pf_theme_cur.chip_on_bg
                         : (hovered ? pf_theme_cur.panel_hover
                                    : pf_theme_cur.panel),
                selected ? pf_theme_cur.chip_on_line : PF_COLOR_NONE);
    pf_ui_text(dc, pf_theme_cur.body_sm,
               selected ? pf_theme_cur.text : pf_theme_cur.muted, label, rc,
               DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

/* 功能：绘制输入框：圆角底色、聚焦边框，并显示文本或占位提示。 */
void pf_ui_input(HDC dc, RECT rc, const wchar_t *text,
                 const wchar_t *placeholder, int mono, int focused)
{
    RECT text_rc;
    const wchar_t *shown = (text != NULL && text[0] != L'\0') ? text : placeholder;
    int has_value = text != NULL && text[0] != L'\0';

    (void)mono;
    pf_ui_round(dc, rc, pf_theme_cur.radius_button, pf_theme_cur.bg_input,
                focused ? pf_theme_cur.lime_dim : pf_theme_cur.line);
    text_rc = rc;
    text_rc.left += pf_ui_px(10);
    text_rc.right -= pf_ui_px(8);
    pf_ui_text(dc, pf_theme_cur.connection_input,
               has_value ? pf_theme_cur.text : pf_theme_cur.faint, shown, text_rc,
               DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
               DT_NOPREFIX);
}

/* 功能：绘制空状态提示：在区域中央排布标题和副标题两行文字。 */
void pf_ui_empty(HDC dc, RECT rc, const wchar_t *title,
                 const wchar_t *subtitle)
{
    RECT title_rc = rc;
    RECT sub_rc = rc;
    int title_h = pf_ui_px(22);
    int sub_h = pf_ui_px(18);
    int middle = (rc.top + rc.bottom) / 2;

    title_rc.top = middle - title_h - pf_ui_px(2);
    title_rc.bottom = title_rc.top + title_h;
    sub_rc.top = title_rc.bottom + pf_ui_px(2);
    sub_rc.bottom = sub_rc.top + sub_h;
    /* Degraded layouts can hand over a rect shorter than both lines; keep the
       text inside it instead of painting over the neighbours. */
    if (title_rc.top < rc.top)
        title_rc.top = rc.top;
    if (title_rc.bottom > rc.bottom)
        title_rc.bottom = rc.bottom;
    if (sub_rc.top < title_rc.bottom + pf_ui_px(2))
        sub_rc.top = title_rc.bottom + pf_ui_px(2);
    if (sub_rc.bottom > rc.bottom)
        sub_rc.bottom = rc.bottom;
    pf_ui_text(dc, pf_theme_cur.body, pf_theme_cur.muted, title, title_rc,
               DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    if (sub_rc.bottom > sub_rc.top)
        pf_ui_text(dc, pf_theme_cur.mono_small, pf_theme_cur.faint, subtitle,
                   sub_rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE |
                               DT_END_ELLIPSIS | DT_NOPREFIX);
}
