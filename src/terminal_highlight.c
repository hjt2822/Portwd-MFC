#include "terminal_highlight.h"

#include <stddef.h>
#include <stdint.h>

struct token {
    int start;
    int end;
};

struct keyword_rule {
    const char *word;
    pf_highlight_role role;
};

static const struct keyword_rule keywords[] = {
    {"ERROR", PF_HL_ERROR},
    {"FATAL", PF_HL_ERROR},
    {"FAILED", PF_HL_ERROR},
    {"WARN", PF_HL_WARNING},
    {"WARNING", PF_HL_WARNING},
    {"SUCCESS", PF_HL_SUCCESS},
    {"OK", PF_HL_SUCCESS}
};

/* 功能：按列坐标读取单元格的首个 Unicode 字符（空单元格返回空格）；全程使用列号而非字节偏移。 */
static uint32_t character(const VTermScreenCell *cells, int col)
{
    return cells[col].chars[0] ? cells[col].chars[0] : ' ';
}

/* 功能：判断字符是否为空格或制表符。 */
static int is_space(uint32_t ch)
{
    return ch == ' ' || ch == '\t';
}

/* 功能：判断字符是否为十进制数字。 */
static int is_digit(uint32_t ch)
{
    return ch >= '0' && ch <= '9';
}

/* 功能：判断字符是否构成单词（字母、数字、下划线或非 ASCII 字符）。 */
static int is_word(uint32_t ch)
{
    /* Treat non-ASCII letters/marks conservatively as word constituents too. */
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
           is_digit(ch) || ch == '_' || ch >= 128;
}

/* 功能：比较指定列区间与 ASCII 文本是否相等，可选忽略大小写；遇到宽字符或长度不符即失败。 */
static int token_equals(const VTermScreenCell *cells, struct token token,
                        const char *text, int fold_case)
{
    int col;
    for (col = token.start; col < token.end; ++col, ++text) {
        uint32_t ch = character(cells, col);
        if (!*text || cells[col].chars[1])
            return 0;
        if (fold_case && ch >= 'a' && ch <= 'z')
            ch -= 'a' - 'A';
        if (ch != (unsigned char)*text)
            return 0;
    }
    return *text == '\0';
}

/* 功能：判断区间内容是否全部为单列十进制数字。 */
static int digits(const VTermScreenCell *cells, struct token token)
{
    int col;
    if (token.start == token.end)
        return 0;
    for (col = token.start; col < token.end; ++col)
        if (!is_digit(character(cells, col)) || cells[col].chars[1])
            return 0;
    return 1;
}

/* 功能：识别行首 10 列的 Unix 权限串（如 -rwxr-xr-x），合法时返回 1。 */
static int permissions(const VTermScreenCell *cells, int cols)
{
    static const char *const allowed[] = {
        "-dlbcps", "r-", "w-", "x-sS", "r-", "w-", "x-sS",
        "r-", "w-", "x-tT"
    };
    int col;
    if (cols <= 10 || !is_space(character(cells, 10)))
        return 0;
    for (col = 0; col < 10; ++col) {
        const char *p = allowed[col];
        uint32_t ch = character(cells, col);
        while (*p && ch != (unsigned char)*p)
            ++p;
        if (!*p || cells[col].chars[1])
            return 0;
    }
    return 1;
}

/* 功能：校验 ls -l 输出中的月份、日期和时间字段是否合法。 */
static int valid_date(const VTermScreenCell *cells, const struct token *fields)
{
    static const char *const months[] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };
    struct token day = fields[6], time = fields[7];
    size_t month;
    int day_value = 0, col, length = time.end - time.start;
    for (month = 0; month < sizeof(months) / sizeof(months[0]); ++month)
        if (token_equals(cells, fields[5], months[month], 0))
            break;
    if (month == sizeof(months) / sizeof(months[0]) ||
        day.end - day.start > 2 || !digits(cells, day))
        return 0;
    for (col = day.start; col < day.end; ++col)
        day_value = day_value * 10 + (int)(character(cells, col) - '0');
    if (day_value < 1 || day_value > 31)
        return 0;
    if (length == 4)
        return digits(cells, time);
    if (length == 5 && character(cells, time.start + 2) == ':' &&
        !cells[time.start + 2].chars[1]) {
        struct token hour = {time.start, time.start + 2};
        struct token minute = {time.start + 3, time.end};
        return digits(cells, hour) && digits(cells, minute) &&
               (character(cells, hour.start) - '0') * 10 +
                   character(cells, hour.start + 1) - '0' < 24 &&
               (character(cells, minute.start) - '0') * 10 +
                   character(cells, minute.start + 1) - '0' < 60;
    }
    return 0;
}

/* 功能：尝试把整行识别为 ls -l 文件列表；成功时按目录/链接/可执行文件为文件名着色并返回 1。 */
static int highlight_listing(const VTermScreenCell *cells, int cols,
                              pf_highlight_role *roles)
{
    struct token fields[8];
    pf_highlight_role role = PF_HL_NONE;
    int field, col = 0, name_start, name_end;
    uint32_t type;
    if (!permissions(cells, cols))
        return 0;
    for (field = 0; field < 8; ++field) {
        while (col < cols && is_space(character(cells, col)))
            ++col;
        fields[field].start = col;
        while (col < cols && !is_space(character(cells, col)))
            ++col;
        fields[field].end = col;
        if (fields[field].start == col)
            return 0;
    }
    if (!digits(cells, fields[1]) || !digits(cells, fields[4]) ||
        !valid_date(cells, fields))
        return 0;
    while (col < cols && is_space(character(cells, col)))
        ++col;
    name_start = col;
    name_end = cols;
    while (name_end > name_start && is_space(character(cells, name_end - 1)))
        --name_end;
    if (name_start == name_end)
        return 0;
    type = character(cells, 0);
    if (type == 'd')
        role = PF_HL_DIRECTORY;
    else if (type == 'l')
        role = PF_HL_LINK;
    else if (type == '-') {
        for (col = 3; col <= 9; col += 3) {
            uint32_t ch = character(cells, col);
            if (ch == 'x' || ch == 's' || ch == 't')
                role = PF_HL_EXECUTABLE;
        }
    }
    if (type == 'l') {
        for (col = name_start; col < name_end - 3; ++col)
            if (character(cells, col) == ' ' &&
                character(cells, col + 1) == '-' &&
                character(cells, col + 2) == '>' &&
                character(cells, col + 3) == ' ') {
                name_end = col;
                break;
            }
    }
    for (col = name_start; col < name_end; ++col)
        roles[col] = role;
    return 1;
}

/* 功能：为一整行终端文本计算高亮角色：优先识别文件列表，否则高亮 ERROR/WARN/OK 等关键词。 */
void pf_highlight_line(const VTermScreenCell *cells, int cols,
                       pf_highlight_role *roles)
{
    int col;
    if (!roles || cols <= 0)
        return;
    for (col = 0; col < cols; ++col)
        roles[col] = PF_HL_NONE;
    if (!cells)
        return;
    if (!highlight_listing(cells, cols, roles)) {
        col = 0;
        while (col < cols) {
            struct token token;
            size_t rule;
            if (!is_word(character(cells, col))) {
                ++col;
                continue;
            }
            token.start = col;
            do { ++col; } while (col < cols && is_word(character(cells, col)));
            token.end = col;
            for (rule = 0; rule < sizeof(keywords) / sizeof(keywords[0]); ++rule)
                if (token_equals(cells, token, keywords[rule].word, 1)) {
                    int i;
                    for (i = token.start; i < token.end; ++i)
                        roles[i] = keywords[rule].role;
                    break;
                }
        }
    }
    /* libvterm marks trailing cells with UINT32_MAX; width also handles
     * consumers that represent a continuation with an empty cell instead. */
    for (col = 1; col < cols; ++col)
        if (cells[col].chars[0] == UINT32_MAX || cells[col - 1].width == 2)
            roles[col] = roles[col - 1];
}
