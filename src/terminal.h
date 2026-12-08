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

/* 功能：创建终端实例并绑定输出回调，初始化屏幕与回滚缓冲。 */
pf_terminal *pf_terminal_create(int rows, int cols,
                                pf_terminal_output_cb output, void *opaque);
/* 功能：销毁终端及其全部回滚和临时缓冲。 */
void pf_terminal_destroy(pf_terminal *terminal);
/* 功能：向终端写入远端字节并刷新屏幕状态。 */
void pf_terminal_feed(pf_terminal *terminal, const char *bytes, size_t length);
/* 功能：调整终端行列数，必要时重建回滚缓冲。 */
void pf_terminal_resize(pf_terminal *terminal, int rows, int cols);
/* 功能：获取终端状态快照。 */
int pf_terminal_get_info(pf_terminal *terminal, pf_terminal_info *info);
/* 功能：读取可见屏幕指定单元格。 */
int pf_terminal_get_cell(pf_terminal *terminal, int row, int col,
                         VTermScreenCell *cell);
/* 功能：读取回滚缓冲区指定单元格。 */
int pf_terminal_get_scrollback_cell(pf_terminal *terminal, int row, int col,
                                    VTermScreenCell *cell);
/* Stored history payload only; excludes metadata, scratch and libvterm. */
size_t pf_terminal_history_bytes(const pf_terminal *terminal);
/* 功能：估算回滚缓冲区未压缩时的字节数。 */
size_t pf_terminal_history_raw_bytes(const pf_terminal *terminal);
/* 功能：返回回滚缓冲区的行数。 */
int pf_terminal_scrollback_count(const pf_terminal *terminal);
/* 功能：设置回滚查看偏移并返回夹取后的值。 */
int pf_terminal_set_scrollback_offset(pf_terminal *terminal, int offset);
/* 功能：返回当前回滚查看偏移。 */
int pf_terminal_scrollback_offset(const pf_terminal *terminal);
/* 功能：发送功能键及修饰键。 */
void pf_terminal_key(pf_terminal *terminal, VTermKey key, VTermModifier mods);
/* 功能：发送 Unicode 字符及修饰键。 */
void pf_terminal_text(pf_terminal *terminal, uint32_t codepoint,
                      VTermModifier mods);
/* Inclusive cells in history+screen coordinates. Caller frees UTF-8 result.
 * Hard/soft screen row boundaries are exported as CRLF. */
char *pf_terminal_copy_range(pf_terminal *terminal, int row1, int col1,
                              int row2, int col2);
/* Build one packet without invoking the external output callback. libvterm's
 * keyboard start/end paste APIs emit markers only in DECSET 2004 mode.
 * Returns -1 on insufficient capacity; no partial packet may be submitted. */
int pf_terminal_build_paste(pf_terminal *terminal, const char *text, size_t length,
                            char *packet, size_t capacity, size_t *packet_length);
/* 功能：进入终端粘贴模式。 */
void pf_terminal_paste_begin(pf_terminal *terminal);
/* 功能：结束终端粘贴模式。 */
void pf_terminal_paste_end(pf_terminal *terminal);

#endif
