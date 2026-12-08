#include "terminal.h"

#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#define HISTORY_BYTE_LIMIT (16u * 1024u * 1024u)

typedef struct {
    unsigned char *data;
    size_t bytes;
    int compressed;
} history_line;

struct pf_terminal {
    VTerm *vt;
    VTermState *state;
    VTermScreen *screen;
    pf_terminal_output_cb output;
    void *output_opaque;
    pf_terminal_info info;
    history_line *scrollback;
    size_t history_bytes;
    VTermScreenCell *decoded;
    unsigned char *compressed_scratch;
    size_t compressed_capacity;
    int history_cols;
    int decoded_slot;
    int scrollback_capacity;
    int scrollback_head;
    int scrollback_count;
    int scrollback_offset;
    char *paste_packet;
    size_t paste_capacity, paste_length;
    int paste_overflow;
};

/* 功能：终端输出回调：构建粘贴序列期间先写入缓存，否则把字节转发给上层输出回调。 */
static void output_cb(const char *bytes, size_t length, void *opaque)
{
    pf_terminal *terminal = opaque;
    if (terminal->paste_packet != NULL) {
        if (length > terminal->paste_capacity - terminal->paste_length)
            terminal->paste_overflow = 1;
        else {
            memcpy(terminal->paste_packet + terminal->paste_length, bytes, length);
            terminal->paste_length += length;
        }
        return;
    }
    if (terminal->output != NULL)
        terminal->output(bytes, length, terminal->output_opaque);
}

/* 功能：终端属性回调：把光标显示/闪烁/形状、备用屏、鼠标模式、焦点上报等属性同步到状态快照。 */
static int termprop_cb(VTermProp prop, VTermValue *value, void *opaque)
{
    pf_terminal *terminal = opaque;
    switch (prop) {
    case VTERM_PROP_CURSORVISIBLE:
        terminal->info.cursor_visible = value->boolean;
        break;
    case VTERM_PROP_CURSORBLINK:
        terminal->info.cursor_blink = value->boolean;
        break;
    case VTERM_PROP_CURSORSHAPE:
        terminal->info.cursor_shape = value->number;
        break;
    case VTERM_PROP_ALTSCREEN:
        terminal->info.alternate_screen = value->boolean;
        if (value->boolean)
            terminal->scrollback_offset = 0;
        break;
    case VTERM_PROP_MOUSE:
        terminal->info.mouse_mode = value->number;
        break;
    case VTERM_PROP_FOCUSREPORT:
        terminal->info.focus_reporting = value->boolean;
        break;
    default:
        break;
    }
    return 1;
}

/* 功能：光标移动回调：记录最新光标位置和可见状态。 */
static int cursor_cb(VTermPos pos, VTermPos oldpos, int visible, void *opaque)
{
    pf_terminal *terminal = opaque;
    (void)oldpos;
    terminal->info.cursor = pos;
    terminal->info.cursor_visible = visible;
    return 1;
}

/* 功能：屏幕损坏回调：本实现不跟踪脏矩形，仅返回成功，绘制由上层按需刷新。 */
static int damage_cb(VTermRect rect, void *opaque)
{
    (void)rect;
    (void)opaque;
    return 1;
}

/* 功能：释放回滚缓冲区指定槽位的数据，扣减占用字节并清除解码缓存标记。 */
static void history_release(pf_terminal *terminal, int slot)
{
    history_line *line = &terminal->scrollback[slot];
    terminal->history_bytes -= line->bytes;
    free(line->data);
    memset(line, 0, sizeof(*line));
    terminal->decoded_slot = -1;
}

/* 功能：把指定回滚槽位解压或复制到解码缓冲区，同一槽位重复访问时直接复用缓存。 */
static int history_decode(pf_terminal *terminal, int slot)
{
    history_line *line = &terminal->scrollback[slot];
    size_t raw = (size_t)terminal->history_cols * sizeof(VTermScreenCell);
    if (terminal->decoded_slot == slot)
        return 1;
    if (!line->data || !terminal->decoded)
        return 0;
    if (line->compressed) {
        uLongf length = (uLongf)raw;
        if (uncompress((Bytef *)terminal->decoded, &length, line->data,
                       (uLong)line->bytes) != Z_OK || length != raw)
            return 0;
    } else {
        if (line->bytes != raw)
            return 0;
        memcpy(terminal->decoded, line->data, raw);
    }
    terminal->decoded_slot = slot;
    return 1;
}

/* 功能：把一行移出屏幕的单元格压缩后压入回滚缓冲区；超出槽位或字节上限时淘汰最旧行。 */
static int sb_pushline(int cols, const VTermScreenCell *cells, void *opaque)
{
    pf_terminal *terminal = opaque;
    int slot, compressed = 0;
    size_t bytes = (size_t)cols * sizeof(*cells);
    const unsigned char *source = (const unsigned char *)cells;
    unsigned char *copy;
    uLongf packed = (uLongf)terminal->compressed_capacity;
    if (cols != terminal->history_cols || terminal->scrollback == NULL)
        return 0;
    if (compress2(terminal->compressed_scratch, &packed, source,
                  (uLong)bytes, Z_BEST_SPEED) == Z_OK && packed < bytes) {
        source = terminal->compressed_scratch;
        bytes = (size_t)packed;
        compressed = 1;
    }
    if (bytes > HISTORY_BYTE_LIMIT)
        return 0;
    copy = malloc(bytes);
    if (copy == NULL)
        return 0;
    memcpy(copy, source, bytes);
    while (terminal->scrollback_count &&
           (terminal->scrollback_count == terminal->scrollback_capacity ||
            terminal->history_bytes + bytes > HISTORY_BYTE_LIMIT)) {
        history_release(terminal, terminal->scrollback_head);
        terminal->scrollback_head =
            (terminal->scrollback_head + 1) % terminal->scrollback_capacity;
        terminal->scrollback_count--;
    }
    slot = (terminal->scrollback_head + terminal->scrollback_count) %
           terminal->scrollback_capacity;
    terminal->scrollback[slot].data = copy;
    terminal->scrollback[slot].bytes = bytes;
    terminal->scrollback[slot].compressed = compressed;
    terminal->history_bytes += bytes;
    terminal->decoded_slot = -1;
    terminal->scrollback_count++;
    if (terminal->scrollback_offset > 0)
        terminal->scrollback_offset++;
    if (terminal->scrollback_offset > terminal->scrollback_count)
        terminal->scrollback_offset = terminal->scrollback_count;
    return 1;
}

/* 功能：libvterm 新版 pushline 回调适配：忽略 continuation 标记，转调 sb_pushline。 */
static int sb_pushline4(int cols, const VTermScreenCell *cells,
                        bool continuation, void *opaque)
{
    (void)continuation;
    return sb_pushline(cols, cells, opaque);
}

/* 功能：从回滚缓冲区取回最新一行交给屏幕（反向滚动），解码成功后释放该行。 */
static int sb_popline(int cols, VTermScreenCell *cells, void *opaque)
{
    pf_terminal *terminal = opaque;
    int slot;
    if (cols != terminal->history_cols || terminal->scrollback_count == 0 ||
        terminal->scrollback == NULL)
        return 0;
    slot = (terminal->scrollback_head + terminal->scrollback_count - 1) %
           terminal->scrollback_capacity;
    if (!history_decode(terminal, slot))
        return 0;
    memcpy(cells, terminal->decoded, (size_t)cols * sizeof(*cells));
    history_release(terminal, slot);
    terminal->scrollback_count--;
    if (terminal->scrollback_offset > terminal->scrollback_count)
        terminal->scrollback_offset = terminal->scrollback_count;
    return 1;
}

/* 功能：清空全部回滚行并重置读写位置、行数和查看偏移。 */
static int sb_clear(void *opaque)
{
    pf_terminal *terminal = opaque;
    for (int i = 0; i < terminal->scrollback_count; i++)
        history_release(terminal, (terminal->scrollback_head + i) %
                                  terminal->scrollback_capacity);
    terminal->decoded_slot = -1;
    terminal->scrollback_head = 0;
    terminal->scrollback_count = 0;
    terminal->scrollback_offset = 0;
    return 1;
}

/* 功能：按终端列数重建回滚存储与解码/压缩临时缓冲区；列数非法时只清空旧数据。 */
static void scrollback_allocate(pf_terminal *terminal, int cols)
{
    size_t raw;
    sb_clear(terminal);
    free(terminal->decoded);
    free(terminal->compressed_scratch);
    terminal->decoded = NULL;
    terminal->compressed_scratch = NULL;
    terminal->history_cols = 0;
    if (cols < 1 || cols > 65536)
        return;
    raw = (size_t)cols * sizeof(VTermScreenCell);
    if (terminal->scrollback == NULL)
        terminal->scrollback = calloc(PF_TERMINAL_SCROLLBACK_MAX,
                                       sizeof(history_line));
    terminal->decoded = malloc(raw);
    terminal->compressed_capacity = (size_t)compressBound((uLong)raw);
    terminal->compressed_scratch = malloc(terminal->compressed_capacity);
    if (!terminal->scrollback || !terminal->decoded || !terminal->compressed_scratch)
        return;
    terminal->scrollback_capacity = PF_TERMINAL_SCROLLBACK_MAX;
    terminal->history_cols = cols;
}

/* 功能：创建终端实例，初始化 libvterm 屏幕/状态、回滚缓冲及输入输出回调。 */
pf_terminal *pf_terminal_create(int rows, int cols,
                                pf_terminal_output_cb output, void *opaque)
{
    static const VTermScreenCallbacks screen_callbacks = {
        .damage = damage_cb,
        .movecursor = cursor_cb,
        .settermprop = termprop_cb,
        .sb_pushline = sb_pushline,
        .sb_popline = sb_popline,
        .sb_clear = sb_clear,
        .sb_pushline4 = sb_pushline4
    };
    pf_terminal *terminal;
    if (rows < 1) rows = 1;
    if (cols < 1) cols = 1;
    terminal = calloc(1, sizeof(*terminal));
    if (terminal == NULL)
        return NULL;
    terminal->vt = vterm_new(rows, cols);
    if (terminal->vt == NULL) {
        free(terminal);
        return NULL;
    }
    terminal->screen = vterm_obtain_screen(terminal->vt);
    if (terminal->screen == NULL) {
        vterm_free(terminal->vt);
        free(terminal);
        return NULL;
    }
    terminal->state = vterm_obtain_state(terminal->vt);
    terminal->output = output;
    terminal->output_opaque = opaque;
    terminal->info.rows = rows;
    terminal->info.cols = cols;
    terminal->info.cursor_visible = 1;
    terminal->info.cursor_blink = 1;
    scrollback_allocate(terminal, cols);
    vterm_set_utf8(terminal->vt, 1);
    vterm_output_set_callback(terminal->vt, output_cb, terminal);
    vterm_screen_set_callbacks(terminal->screen, &screen_callbacks, terminal);
    vterm_screen_callbacks_has_pushline4(terminal->screen);
    vterm_screen_enable_altscreen(terminal->screen, 1);
    vterm_screen_set_damage_merge(terminal->screen, VTERM_DAMAGE_SCREEN);
    vterm_screen_reset(terminal->screen, 1);
    vterm_screen_flush_damage(terminal->screen);
    return terminal;
}

/* 功能：销毁终端：释放 libvterm、回滚行数据、解码/压缩缓冲和终端对象。 */
void pf_terminal_destroy(pf_terminal *terminal)
{
    if (terminal == NULL)
        return;
    vterm_free(terminal->vt);
    sb_clear(terminal);
    free(terminal->decoded);
    free(terminal->compressed_scratch);
    free(terminal->scrollback);
    free(terminal);
}

/* 功能：向终端写入远端字节，刷新屏幕损坏并同步光标位置。 */
void pf_terminal_feed(pf_terminal *terminal, const char *bytes, size_t length)
{
    if (terminal == NULL || bytes == NULL || length == 0)
        return;
    vterm_input_write(terminal->vt, bytes, length);
    vterm_screen_flush_damage(terminal->screen);
    vterm_state_get_cursorpos(terminal->state, &terminal->info.cursor);
}

/* 功能：调整终端行列数；列数变化时重建回滚缓冲，随后刷新屏幕并同步光标。 */
void pf_terminal_resize(pf_terminal *terminal, int rows, int cols)
{
    if (terminal == NULL)
        return;
    if (rows < 1) rows = 1;
    if (cols < 1) cols = 1;
    if (cols != terminal->info.cols)
        scrollback_allocate(terminal, cols);
    terminal->info.rows = rows;
    terminal->info.cols = cols;
    vterm_set_size(terminal->vt, rows, cols);
    vterm_screen_flush_damage(terminal->screen);
    vterm_state_get_cursorpos(terminal->state, &terminal->info.cursor);
}

/* 功能：输出终端状态快照（行列数、光标、模式等），并顺带更新最新光标位置。 */
int pf_terminal_get_info(pf_terminal *terminal, pf_terminal_info *info)
{
    if (terminal == NULL || info == NULL)
        return -1;
    vterm_state_get_cursorpos(terminal->state, &terminal->info.cursor);
    *info = terminal->info;
    return 0;
}

/* 功能：读取可见屏幕区域内指定行列的单元格，越界时返回 0。 */
int pf_terminal_get_cell(pf_terminal *terminal, int row, int col,
                         VTermScreenCell *cell)
{
    VTermPos pos;
    if (terminal == NULL || cell == NULL || row < 0 || col < 0 ||
        row >= terminal->info.rows || col >= terminal->info.cols)
        return 0;
    pos.row = row;
    pos.col = col;
    return vterm_screen_get_cell(terminal->screen, pos, cell);
}

/* 功能：读取回滚缓冲区指定行列的单元格（行号从历史顶部开始计），越界或解码失败返回 0。 */
int pf_terminal_get_scrollback_cell(pf_terminal *terminal, int row, int col,
                                    VTermScreenCell *cell)
{
    int index;
    int slot;
    if (terminal == NULL || cell == NULL || row < 0 ||
        col < 0 || col >= terminal->info.cols)
        return 0;
    index = row;
    if (index < 0 || index >= terminal->scrollback_count)
        return 0;
    slot = (terminal->scrollback_head + index) % terminal->scrollback_capacity;
    if (col >= terminal->history_cols || !history_decode(terminal, slot))
        return 0;
    *cell = terminal->decoded[col];
    return 1;
}

/* 功能：返回回滚缓冲区当前实际占用的字节数（压缩后的存储量）。 */
size_t pf_terminal_history_bytes(const pf_terminal *terminal)
{
    return terminal ? terminal->history_bytes : 0;
}

/* 功能：按行数 × 列数 × 单元格大小估算回滚缓冲区未压缩时的字节数。 */
size_t pf_terminal_history_raw_bytes(const pf_terminal *terminal)
{
    return terminal ? (size_t)terminal->scrollback_count *
        (size_t)terminal->history_cols * sizeof(VTermScreenCell) : 0;
}

/* 功能：返回回滚缓冲区当前保存的行数。 */
int pf_terminal_scrollback_count(const pf_terminal *terminal)
{
    return terminal != NULL ? terminal->scrollback_count : 0;
}

/* 功能：设置回滚查看偏移并夹取到有效范围，返回实际生效的偏移。 */
int pf_terminal_set_scrollback_offset(pf_terminal *terminal, int offset)
{
    if (terminal == NULL)
        return -1;
    if (offset < 0) offset = 0;
    if (offset > terminal->scrollback_count)
        offset = terminal->scrollback_count;
    terminal->scrollback_offset = offset;
    return terminal->scrollback_offset;
}

/* 功能：返回当前回滚查看偏移（0 表示停在屏幕底部）。 */
int pf_terminal_scrollback_offset(const pf_terminal *terminal)
{
    return terminal != NULL ? terminal->scrollback_offset : 0;
}

/* 功能：把功能键及修饰键转换为终端转义序列并发送。 */
void pf_terminal_key(pf_terminal *terminal, VTermKey key, VTermModifier mods)
{
    if (terminal != NULL)
        vterm_keyboard_key(terminal->vt, key, mods);
}

/* 功能：把 Unicode 码点及修饰键编码为终端输入并发送。 */
void pf_terminal_text(pf_terminal *terminal, uint32_t codepoint,
                      VTermModifier mods)
{
    if (terminal != NULL)
        vterm_keyboard_unichar(terminal->vt, codepoint, mods);
}

/* 功能：按统一行号读取单元格，自动区分回滚历史区与可见屏幕区。 */
static int range_cell(pf_terminal *terminal, int row, int col,
                      VTermScreenCell *cell)
{
    int history = pf_terminal_scrollback_count(terminal);
    return row < history
        ? pf_terminal_get_scrollback_cell(terminal, row, col, cell)
        : pf_terminal_get_cell(terminal, row - history, col, cell);
}

/* 功能：把矩形选区（可跨回滚区）转换为 UTF-8 文本，自动交换反向端点并正确处理宽字符。 */
char *pf_terminal_copy_range(pf_terminal *terminal, int row1, int col1,
                              int row2, int col2)
{
    pf_terminal_info info;
    size_t used = 0, capacity;
    char *text;
    if (!terminal || pf_terminal_get_info(terminal, &info) != 0) return NULL;
    if (row1 > row2 || (row1 == row2 && col1 > col2)) {
        int t = row1; row1 = row2; row2 = t;
        t = col1; col1 = col2; col2 = t;
    }
    if (row1 < 0 || row2 >= pf_terminal_scrollback_count(terminal) + info.rows ||
        col1 < 0 || col2 < 0 || col1 >= info.cols || col2 >= info.cols) return NULL;
    capacity = (size_t)(row2 - row1 + 1) *
        ((size_t)info.cols * VTERM_MAX_CHARS_PER_CELL * 4 + 2) + 1;
    text = malloc(capacity);
    if (!text) return NULL;
    for (int row = row1; row <= row2; row++) {
        int start = row == row1 ? col1 : 0;
        int end = row == row2 ? col2 : info.cols - 1;
        VTermScreenCell cell;
        /* A selection touching a wide continuation includes its base cell. */
        if (start > 0 && range_cell(terminal, row, start, &cell) &&
            (cell.width == 0 || cell.chars[0] == UINT32_MAX)) start--;
        for (int col = start; col <= end; col++) {
            if (!range_cell(terminal, row, col, &cell)) continue;
            if (cell.width == 0 || cell.chars[0] == UINT32_MAX) continue;
            for (int k = 0; k < VTERM_MAX_CHARS_PER_CELL; k++) {
                uint32_t cp = cell.chars[k];
                if (!cp) { if (k) break; cp = ' '; }
                if (cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) cp = 0xfffd;
                if (cp < 0x80) text[used++] = (char)cp;
                else if (cp < 0x800) {
                    text[used++] = (char)(0xc0 | (cp >> 6));
                    text[used++] = (char)(0x80 | (cp & 63));
                } else if (cp < 0x10000) {
                    text[used++] = (char)(0xe0 | (cp >> 12));
                    text[used++] = (char)(0x80 | ((cp >> 6) & 63));
                    text[used++] = (char)(0x80 | (cp & 63));
                } else {
                    text[used++] = (char)(0xf0 | (cp >> 18));
                    text[used++] = (char)(0x80 | ((cp >> 12) & 63));
                    text[used++] = (char)(0x80 | ((cp >> 6) & 63));
                    text[used++] = (char)(0x80 | (cp & 63));
                }
                if (!cell.chars[0]) break;
            }
        }
        if (row < row2) { text[used++] = '\r'; text[used++] = '\n'; }
    }
    text[used] = 0;
    return text;
}

/* 功能：把待粘贴文本包装成终端的 bracketed-paste 序列写入 packet，缓冲区不足时失败。 */
int pf_terminal_build_paste(pf_terminal *terminal, const char *text, size_t length,
                            char *packet, size_t capacity, size_t *packet_length)
{
    if (packet_length) *packet_length = 0;
    if (!terminal || !text || !packet || !packet_length || terminal->paste_packet)
        return -1;
    terminal->paste_packet = packet;
    terminal->paste_capacity = capacity;
    terminal->paste_length = 0;
    terminal->paste_overflow = 0;
    vterm_keyboard_start_paste(terminal->vt);
    output_cb(text, length, terminal);
    vterm_keyboard_end_paste(terminal->vt);
    terminal->paste_packet = NULL;
    if (terminal->paste_overflow) return -1;
    *packet_length = terminal->paste_length;
    return 0;
}

/* 功能：通知终端进入粘贴模式（发送起始转义序列）。 */
void pf_terminal_paste_begin(pf_terminal *terminal)
{
    if (terminal != NULL)
        vterm_keyboard_start_paste(terminal->vt);
}

/* 功能：通知终端结束粘贴模式（发送结束转义序列）。 */
void pf_terminal_paste_end(pf_terminal *terminal)
{
    if (terminal != NULL)
        vterm_keyboard_end_paste(terminal->vt);
}
