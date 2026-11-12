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

static int cursor_cb(VTermPos pos, VTermPos oldpos, int visible, void *opaque)
{
    pf_terminal *terminal = opaque;
    (void)oldpos;
    terminal->info.cursor = pos;
    terminal->info.cursor_visible = visible;
    return 1;
}

static int damage_cb(VTermRect rect, void *opaque)
{
    (void)rect;
    (void)opaque;
    return 1;
}

static void history_release(pf_terminal *terminal, int slot)
{
    history_line *line = &terminal->scrollback[slot];
    terminal->history_bytes -= line->bytes;
    free(line->data);
    memset(line, 0, sizeof(*line));
    terminal->decoded_slot = -1;
}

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

static int sb_pushline4(int cols, const VTermScreenCell *cells,
                        bool continuation, void *opaque)
{
    (void)continuation;
    return sb_pushline(cols, cells, opaque);
}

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

void pf_terminal_feed(pf_terminal *terminal, const char *bytes, size_t length)
{
    if (terminal == NULL || bytes == NULL || length == 0)
        return;
    vterm_input_write(terminal->vt, bytes, length);
    vterm_screen_flush_damage(terminal->screen);
    vterm_state_get_cursorpos(terminal->state, &terminal->info.cursor);
}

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

int pf_terminal_get_info(pf_terminal *terminal, pf_terminal_info *info)
{
    if (terminal == NULL || info == NULL)
        return -1;
    vterm_state_get_cursorpos(terminal->state, &terminal->info.cursor);
    *info = terminal->info;
    return 0;
}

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

size_t pf_terminal_history_bytes(const pf_terminal *terminal)
{
    return terminal ? terminal->history_bytes : 0;
}

size_t pf_terminal_history_raw_bytes(const pf_terminal *terminal)
{
    return terminal ? (size_t)terminal->scrollback_count *
        (size_t)terminal->history_cols * sizeof(VTermScreenCell) : 0;
}

int pf_terminal_scrollback_count(const pf_terminal *terminal)
{
    return terminal != NULL ? terminal->scrollback_count : 0;
}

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

int pf_terminal_scrollback_offset(const pf_terminal *terminal)
{
    return terminal != NULL ? terminal->scrollback_offset : 0;
}

void pf_terminal_key(pf_terminal *terminal, VTermKey key, VTermModifier mods)
{
    if (terminal != NULL)
        vterm_keyboard_key(terminal->vt, key, mods);
}

void pf_terminal_text(pf_terminal *terminal, uint32_t codepoint,
                      VTermModifier mods)
{
    if (terminal != NULL)
        vterm_keyboard_unichar(terminal->vt, codepoint, mods);
}

static int range_cell(pf_terminal *terminal, int row, int col,
                      VTermScreenCell *cell)
{
    int history = pf_terminal_scrollback_count(terminal);
    return row < history
        ? pf_terminal_get_scrollback_cell(terminal, row, col, cell)
        : pf_terminal_get_cell(terminal, row - history, col, cell);
}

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

void pf_terminal_paste_begin(pf_terminal *terminal)
{
    if (terminal != NULL)
        vterm_keyboard_start_paste(terminal->vt);
}

void pf_terminal_paste_end(pf_terminal *terminal)
{
    if (terminal != NULL)
        vterm_keyboard_end_paste(terminal->vt);
}
