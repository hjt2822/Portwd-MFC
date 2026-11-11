#ifndef PF_TERMINAL_HIGHLIGHT_H
#define PF_TERMINAL_HIGHLIGHT_H

#include <vterm.h>

typedef enum pf_highlight_role {
    PF_HL_NONE = 0,
    PF_HL_DIRECTORY,
    PF_HL_EXECUTABLE,
    PF_HL_LINK,
    PF_HL_ERROR,
    PF_HL_WARNING,
    PF_HL_SUCCESS,
    PF_HL_COUNT
} pf_highlight_role;

/* Assign one role per terminal column without modifying cells. The caller
 * supplies cols output entries. NULL cells clears the output; NULL roles or
 * nonpositive cols does nothing. Wide-character continuation columns receive
 * the same role as their leading cell. ANSI and screen-mode policy is external.
 */
void pf_highlight_line(const VTermScreenCell *cells, int cols,
                       pf_highlight_role *roles);

#endif
