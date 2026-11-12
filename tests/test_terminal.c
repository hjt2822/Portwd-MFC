#include "terminal.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
    return 1; \
} } while (0)

struct output_capture {
    char bytes[256];
    size_t length;
};

static void capture_output(const char *bytes, size_t length, void *opaque)
{
    struct output_capture *capture = opaque;
    if (length > sizeof(capture->bytes) - capture->length)
        return;
    memcpy(capture->bytes + capture->length, bytes, length);
    capture->length += length;
}

static int cell_is(pf_terminal *terminal, int row, int col, uint32_t cp)
{
    VTermScreenCell cell;
    return pf_terminal_get_cell(terminal, row, col, &cell) &&
           cell.chars[0] == cp;
}

int main(void)
{
    struct output_capture output = {{0}, 0};
    pf_terminal *terminal = pf_terminal_create(3, 8, capture_output, &output);
    pf_terminal_info info;
    CHECK(terminal != NULL);
    {
        char packet[2048];
        size_t length;
        CHECK(pf_terminal_build_paste(terminal, "hello\rworld", 11,
                                     packet, sizeof(packet), &length) == 0);
        CHECK(length == 11 && !memcmp(packet, "hello\rworld", 11));
        CHECK(output.length == 0);
        pf_terminal_feed(terminal, "\x1b[?2004h", 8);
        CHECK(pf_terminal_build_paste(terminal, "x", 1, packet, sizeof(packet), &length) == 0);
        CHECK(length == 13 && !memcmp(packet, "\x1b[200~x\x1b[201~", 13));
        CHECK(output.length == 0);
        CHECK(pf_terminal_build_paste(terminal, "x", 1, packet, 12, &length) == -1);
        CHECK(length == 0 && output.length == 0);
        char boundary[2048];
        memset(boundary, 'p', sizeof(boundary));
        CHECK(pf_terminal_build_paste(terminal, boundary, 2036, packet, sizeof(packet), &length) == 0);
        CHECK(length == 2048);
        CHECK(pf_terminal_build_paste(terminal, boundary, 2037, packet, sizeof(packet), &length) == -1);
        pf_terminal_feed(terminal, "\x1b[?2004l", 8);
        CHECK(pf_terminal_build_paste(terminal, boundary, 2048, packet, sizeof(packet), &length) == 0);
        CHECK(length == 2048 && output.length == 0);
    }
    pf_terminal_feed(terminal, "ab", 2);
    pf_terminal_feed(terminal, "\xe2\x82\xac\x1b[31mR\x1b[0m",
                     strlen("\xe2\x82\xac\x1b[31mR\x1b[0m"));
    CHECK(cell_is(terminal, 0, 0, 'a'));
    CHECK(cell_is(terminal, 0, 1, 'b'));
    CHECK(cell_is(terminal, 0, 2, 0x20ac));
    CHECK(cell_is(terminal, 0, 3, 'R'));
    {
        VTermScreenCell cell;
        CHECK(pf_terminal_get_cell(terminal, 0, 3, &cell));
        CHECK(VTERM_COLOR_IS_INDEXED(&cell.fg) && cell.fg.indexed.idx == 1);
    }
    pf_terminal_feed(terminal, "\r\n1\r\n2\r\n3\r\n4", 15);
    CHECK(pf_terminal_scrollback_count(terminal) >= 2);
    CHECK(pf_terminal_scrollback_count(terminal) <= PF_TERMINAL_SCROLLBACK_MAX);
    {
        VTermScreenCell cell;
        int history = pf_terminal_scrollback_count(terminal);
        CHECK(pf_terminal_get_scrollback_cell(terminal, 0, 0, &cell));
        CHECK(pf_terminal_get_scrollback_cell(terminal, history - 1, 7, &cell));
        CHECK(!pf_terminal_get_scrollback_cell(terminal, history, 0, &cell));
        CHECK(!pf_terminal_get_scrollback_cell(terminal, 0, 8, &cell));
    }
    /* History can be much taller than the current screen. */
    for (int i = 0; i < 40; i++) {
        char line[24];
        int length = snprintf(line, sizeof(line), "\r\nL%02d", i);
        pf_terminal_feed(terminal, line, (size_t)length);
    }
    {
        VTermScreenCell cell;
        int history = pf_terminal_scrollback_count(terminal);
        CHECK(history > 30);
        for (int row = 0; row < history; row++)
            CHECK(pf_terminal_get_scrollback_cell(terminal, row, 0, &cell));
        CHECK(pf_terminal_get_scrollback_cell(terminal, history - 1, 0, &cell));
        CHECK(cell.chars[0] == 'L');
        CHECK(pf_terminal_get_scrollback_cell(terminal, history - 1, 2, &cell));
        CHECK(cell.chars[0] == '6'); /* L36, followed by screen L37..L39 */
        CHECK(!pf_terminal_get_scrollback_cell(terminal, -1, 0, &cell));
        CHECK(!pf_terminal_get_scrollback_cell(terminal, history, 0, &cell));
    }
    CHECK(pf_terminal_set_scrollback_offset(terminal, -1) == 0);
    CHECK(pf_terminal_set_scrollback_offset(terminal, 1) == 1);
    CHECK(pf_terminal_scrollback_offset(terminal) == 1);
    CHECK(pf_terminal_set_scrollback_offset(terminal, 99999) ==
          pf_terminal_scrollback_count(terminal));
    pf_terminal_feed(terminal, "\x1b[?1049h", 8);
    CHECK(pf_terminal_get_info(terminal, &info) == 0);
    CHECK(info.alternate_screen);
    pf_terminal_feed(terminal, "\x1b[?1049l", 8);
    CHECK(pf_terminal_get_info(terminal, &info) == 0);
    CHECK(!info.alternate_screen);
    pf_terminal_resize(terminal, 5, 12);
    CHECK(pf_terminal_get_info(terminal, &info) == 0);
    CHECK(info.rows == 5 && info.cols == 12);
    pf_terminal_text(terminal, 'x', VTERM_MOD_NONE);
    CHECK(output.length != 0);
    CHECK(output.bytes[output.length - 1] == 'x');
    output.length = 0;
    pf_terminal_key(terminal, VTERM_KEY_UP, VTERM_MOD_NONE);
    CHECK(memcmp(output.bytes, "\x1b[1;2A", 6) == 0 ||
          memcmp(output.bytes, "\x1b[A", 3) == 0);
    pf_terminal_destroy(terminal);
    terminal = pf_terminal_create(2, 12, NULL, NULL);
    CHECK(terminal != NULL);
    {
        const char *sample = "Ae\xcc\x81\xe4\xb8\xad\xf0\x9f\x98\x80";
        pf_terminal_feed(terminal, sample, strlen(sample));
        char *copy = pf_terminal_copy_range(terminal, 0, 0, 0, 5);
        CHECK(copy && !strcmp(copy, sample));
        free(copy);
        copy = pf_terminal_copy_range(terminal, 0, 3, 0, 3);
        CHECK(copy && !strcmp(copy, "\xe4\xb8\xad"));
        free(copy);
        copy = pf_terminal_copy_range(terminal, 0, 5, 0, 1);
        CHECK(copy && !strcmp(copy, sample + 1));
        free(copy);
        pf_terminal_feed(terminal, "\r\nnext\r\nlast", 12);
        copy = pf_terminal_copy_range(terminal, 0, 0, 0, 5);
        CHECK(copy && !strcmp(copy, sample));
        free(copy);
        copy = pf_terminal_copy_range(terminal, 1, 0, 2, 3);
        CHECK(copy && !strcmp(copy, "next        \r\nlast"));
        free(copy);
    }
    pf_terminal_destroy(terminal);
    terminal = pf_terminal_create(3, 80, NULL, NULL);
    CHECK(terminal != NULL);
    CHECK(pf_terminal_history_bytes(terminal) == 0);
    for (int i = 0; i < PF_TERMINAL_SCROLLBACK_MAX + 50; i++) {
        const char *line = "\x1b[31m\xe2\x82\xac\x1b[0m history line\r\n";
        pf_terminal_feed(terminal, line, strlen(line));
    }
    CHECK(pf_terminal_scrollback_count(terminal) == PF_TERMINAL_SCROLLBACK_MAX);
    CHECK(pf_terminal_history_bytes(terminal) <
          pf_terminal_history_raw_bytes(terminal) / 2);
    CHECK(pf_terminal_history_bytes(terminal) <= 16u * 1024u * 1024u);
    for (int row = 0; row < PF_TERMINAL_SCROLLBACK_MAX; row++) {
        VTermScreenCell cell;
        CHECK(pf_terminal_get_scrollback_cell(terminal, row, 0, &cell));
        CHECK(cell.chars[0] == 0x20ac);
        CHECK(VTERM_COLOR_IS_INDEXED(&cell.fg) && cell.fg.indexed.idx == 1);
    }
    printf("history payload: %zu bytes; raw cells: %zu bytes\n",
           pf_terminal_history_bytes(terminal),
           pf_terminal_history_raw_bytes(terminal));
    pf_terminal_resize(terminal, 5, 80); /* pop compressed history back to screen */
    CHECK(cell_is(terminal, 0, 0, 0x20ac));
    CHECK(pf_terminal_scrollback_count(terminal) == PF_TERMINAL_SCROLLBACK_MAX - 2);
    pf_terminal_feed(terminal, "\x1b[3J", 4);
    CHECK(pf_terminal_scrollback_count(terminal) == 0);
    CHECK(pf_terminal_history_bytes(terminal) == 0);
    pf_terminal_resize(terminal, 5, 120);
    CHECK(pf_terminal_history_bytes(terminal) == 0);
    pf_terminal_destroy(terminal);
    puts("terminal tests passed");
    return 0;
}
