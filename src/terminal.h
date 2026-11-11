#ifndef PF_TERMINAL_H
#define PF_TERMINAL_H

#include <stddef.h>
#include <stdint.h>
#include <vterm.h>

typedef struct pf_terminal pf_terminal;

#define PF_TERMINAL_SCROLLBACK_MAX 10000

typedef void (*pf_terminal_output_cb)(const char *bytes, size_t length,
                                      void *opaque);

typedef struct {
    int rows;
    int cols;
    VTermPos cursor;
    int cursor_visible;
    int cursor_blink;
    int cursor_shape;
    int alternate_screen;
    int mouse_mode;
    int focus_reporting;
} pf_terminal_info;

pf_terminal *pf_terminal_create(int rows, int cols,
                                pf_terminal_output_cb output, void *opaque);
void pf_terminal_destroy(pf_terminal *terminal);
void pf_terminal_feed(pf_terminal *terminal, const char *bytes, size_t length);
void pf_terminal_resize(pf_terminal *terminal, int rows, int cols);
int pf_terminal_get_info(pf_terminal *terminal, pf_terminal_info *info);
int pf_terminal_get_cell(pf_terminal *terminal, int row, int col,
                         VTermScreenCell *cell);
int pf_terminal_get_scrollback_cell(pf_terminal *terminal, int row, int col,
                                    VTermScreenCell *cell);
/* Stored history payload only; excludes metadata, scratch and libvterm. */
size_t pf_terminal_history_bytes(const pf_terminal *terminal);
size_t pf_terminal_history_raw_bytes(const pf_terminal *terminal);
int pf_terminal_scrollback_count(const pf_terminal *terminal);
int pf_terminal_set_scrollback_offset(pf_terminal *terminal, int offset);
int pf_terminal_scrollback_offset(const pf_terminal *terminal);
void pf_terminal_key(pf_terminal *terminal, VTermKey key, VTermModifier mods);
void pf_terminal_text(pf_terminal *terminal, uint32_t codepoint,
                      VTermModifier mods);
void pf_terminal_paste_begin(pf_terminal *terminal);
void pf_terminal_paste_end(pf_terminal *terminal);

#endif
