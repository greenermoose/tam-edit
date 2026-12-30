/* The editor in a window, drawn through tam-atom. main.c needs only
 * window_run; the rest is here for tests/test_window.c, which draws into
 * memory. */
#ifndef TAM_EDIT_WINDOW_H
#define TAM_EDIT_WINDOW_H

#include "editor.h"

#include <atom/atom.h>
#include <atom/bars.h>
#include <atom/grid.h>

#define WINDOW_TABS 32 /* the most shown in the row of tabs */

/* window_run's result when no window could be opened. */
#define WINDOW_NONE (-1)

struct window {
    editor_t *ed;
    edit_window_t hooks;
    atom_widget *win, *header, *tabs, *grid, *bar, *status;
    atom_widget *question, *question_text, *answers[4];
    tam_tui_press_t press;      /* the first key of a sequence */
    bool capture;               /* the next key is only looked up */
    bool over;                  /* it is closing */
    bool menu;                  /* open the Commands menu after this event */
    char shown_tabs[2048];
    atom_widget *tab_row[WINDOW_TABS + 2]; /* what is in tabs now */
    size_t tab_row_count;
    char hints[160];
    int keys_fd, job_fd, job_timer;
};

/* Build the editor in win. False when out of memory. */
bool window_open(struct window *w, atom_widget *win, editor_t *ed);
void window_close(struct window *w);
/* A key, and an action by its id as the Commands menu does it. */
bool window_key(struct window *w, const tam_key_event_t *key);
void window_action(struct window *w, const char *id);

/* Edit in a window until it closes. Returns the exit status, or WINDOW_NONE
 * with the reason in why. */
int window_run(editor_t *ed, char *why, size_t why_cap);

#endif
