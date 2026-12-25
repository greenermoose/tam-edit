#include "mouse.h"

#include "actions.h"
#include "buffer.h"
#include "clipboard.h"
#include "cursor.h"
#include "pane.h"
#include "prompt.h"

#include <stdlib.h>
#include <string.h>

static int gutter_width(const editor_t *ed, const view_t *v)
{
    if (!ed->config.ruler) return 0;
    int gw = 4;
    if (v->buf->doc.count >= 1000) gw = 5;
    if (v->buf->doc.count >= 10000) gw = 6;
    return gw >= v->w / 2 ? 0 : gw;
}

/* The last row of a view is its status line. */
static int text_rows(const view_t *v)
{
    return v->h > 1 ? v->h - 1 : 1;
}

/* The document position shown at a text cell of the view. Row -1 is the row
 * above the text and row text_rows() the one below it, so that a drag there
 * brings one more row into sight. A negative cell lies left of the text. */
static loc_t cell_to_loc(const editor_t *ed, const view_t *v, int row, int cell)
{
    const edit_doc_t *doc = &v->buf->doc;
    loc_t loc = {0, 0};
    if (doc->count == 0) return loc;

    int tabsize = ed->config.tabsize > 0 ? ed->config.tabsize : 4;
    size_t line = v->top_line < doc->count ? v->top_line : doc->count - 1;

    if (!v->softwrap) {
        if (row < 0) line = line > 0 ? line - 1 : 0;
        else line += (size_t)row;
        if (line >= doc->count) line = doc->count - 1;
        int visual = cell + (int)v->left_col;
        loc.line = line;
        loc.col = edit_visual_to_rune(doc->lines[line], doc->lens[line],
                                      visual > 0 ? visual : 0, tabsize);
        return loc;
    }

    int width = v->w - gutter_width(ed, v);
    if (width < 1) width = 1;
    int sub = 0;
    if (row < 0) {
        if (line > 0) {
            line--;
            sub = (int)edit_softwrap_line_sublines(doc->lines[line], doc->lens[line],
                                                   width, tabsize, v->wordwrap) - 1;
        }
    } else {
        for (;;) {
            int subs = (int)edit_softwrap_line_sublines(doc->lines[line], doc->lens[line],
                                                        width, tabsize, v->wordwrap);
            if (row < subs) {
                sub = row;
                break;
            }
            if (line + 1 >= doc->count) {
                sub = subs - 1;
                break;
            }
            row -= subs;
            line++;
        }
    }
    loc.line = line;
    loc.col = edit_softwrap_vloc_to_rune(doc->lines[line], doc->lens[line], sub,
                                         cell > 0 ? cell : 0, width, tabsize,
                                         v->wordwrap);
    return loc;
}

/* Put the cursor where the pointer is. The view keeps its scroll margin off
 * until the cursor moves away, so the text stays under the pointer. */
static void place_cursor(editor_t *ed, loc_t loc)
{
    ed->cx_line  = loc.line;
    ed->cx_col   = loc.col;
    cursor_clamp(ed);
    ed->goal_col = cursor_goal_col_for(ed, ed->cx_line, ed->cx_col);
    ed->active_view->pointer_placed = true;
    ed->active_view->pointer_loc = (loc_t){ed->cx_line, ed->cx_col};
}

static bool click_tab(editor_t *ed, int x)
{
    int col = 1;
    for (size_t i = 0; i < ed->tabs.count; i++) {
        tab_t *t = ed->tabs.tabs[i];
        char title[128];
        tab_get_title(t, title, sizeof(title));
        int tab_w = (int)strlen(title) + (tab_is_dirty(t) ? 6 : 4);
        if (x >= col && x < col + tab_w) {
            ed->tabs.active = i;
            editor_set_active_view(ed, t->active_view);
            break;
        }
        col += tab_w + 1;
    }
    return true;
}

/* Extend the selection to the pointer. The drag stays with the view it began
 * in, and stops if that view is no longer the active one. */
static bool drag_to(editor_t *ed, const tab_t *tab, int x, int y)
{
    view_t *v = ed->active_view;
    if (ed->prompt.active) return false;
    if (v == NULL || v->buf == NULL || v->id != ed->drag_view) {
        ed->drag_view = 0;
        return false;
    }

    int rows = text_rows(v);
    int row = y - 1 - v->y;
    int cell = x - 1 - v->x - gutter_width(ed, v);
    if (!ed->sel.active) ed->sel.anchor = (loc_t){ed->cx_line, ed->cx_col};
    ed->sel.active = true;

    /* The pointer cannot go above the terminal's first row or beyond its last
     * column, so there the edge itself scrolls: the top once an upward drag
     * has reached it, so that text on the first row can still be selected. */
    if (row == 0 && v->y == 0 && ed->cx_line == v->top_line &&
        ed->sel.anchor.line > v->top_line)
        row = -1;
    if (row < 0) row = v->top_line > 0 ? -1 : 0;
    if (row > rows) row = rows;
    if (!v->softwrap && x >= tab->root->x + tab->root->w) cell++;

    place_cursor(ed, cell_to_loc(ed, v, row, cell));
    ed->sel.cursor = (loc_t){ed->cx_line, ed->cx_col};
    /* Back at the start, nothing is selected. */
    ed->sel.active = ed->sel.anchor.line != ed->sel.cursor.line ||
                     ed->sel.anchor.col != ed->sel.cursor.col;
    ed->mark = false;
    editor_ensure_cursor_visible(ed);
    return true;
}

/* A right click does what Ctrl+V does, wherever the text cursor is. It goes to
 * an open prompt, or else to the split under the pointer. */
static bool right_click(editor_t *ed, const tab_t *tab, int x, int y)
{
    if (ed->prompt.active) {
        size_t len = 0;
        char *text = clipboard_get(&len);
        if (text != NULL) prompt_paste_text(ed, text, len);
        free(text);
        return true;
    }

    view_t *v = pane_hit_test(tab->root, x - 1, y - 1);
    if (v == NULL) return false;
    if (v != ed->active_view) editor_set_active_view(ed, v);
    if (v->buf != NULL) actions_execute(ed, "paste");
    return true;
}

bool mouse_handle_event(editor_t *ed, const tam_key_event_t *ev)
{
    int x = ev->col, y = ev->row;

    if (ev->release) {
        if (ev->button == TAM_MOUSE_LEFT) ed->drag_view = 0;
        return false;
    }
    if (ed->tabs.count == 0 || ed->tabs.active >= ed->tabs.count) return false;
    tab_t *tab = ed->tabs.tabs[ed->tabs.active];

    if (ev->motion) {
        if (ev->button != TAM_MOUSE_LEFT || ed->drag_view == 0) return false;
        return drag_to(ed, tab, x, y);
    }

    if (ev->button == TAM_MOUSE_WHEEL_UP || ev->button == TAM_MOUSE_WHEEL_DOWN) {
        if (ev->mods != 0) return false;
        bool dragging = ed->drag_view != 0;
        view_t *over = pane_hit_test(tab->root, x - 1, y - 1);
        if (!dragging && over != NULL && over != ed->active_view)
            editor_set_active_view(ed, over);
        cursor_move(ed, 0, ev->button == TAM_MOUSE_WHEEL_UP ? -3 : 3, dragging);
        ed->mark = false;
        return true;
    }

    /* A button went down. */
    ed->drag_view = 0;
    bool show_tabbar = ed->config.tabbar == TABBAR_ON ||
                       (ed->config.tabbar == TABBAR_AUTO && ed->tabs.count > 1);
    bool on_tabbar = show_tabbar && y == 1;
    if (ev->button == TAM_MOUSE_RIGHT) {
        if (ev->mods != 0 || on_tabbar) return false;
        return right_click(ed, tab, x, y);
    }
    ed->mark = false;
    if (on_tabbar && ev->button == TAM_MOUSE_LEFT && ev->mods == 0)
        return click_tab(ed, x);

    view_t *v = pane_hit_test(tab->root, x - 1, y - 1);
    if (v == NULL) return true;
    if (v != ed->active_view) editor_set_active_view(ed, v);
    if (v->buf == NULL || ev->button != TAM_MOUSE_LEFT) return true;

    int rows = text_rows(v);
    int row = y - 1 - v->y;
    bool in_text = row < rows;
    if (!in_text) row = rows - 1;
    int cell = x - 1 - v->x - gutter_width(ed, v);
    loc_t loc = cell_to_loc(ed, v, row, cell > 0 ? cell : 0);

    if (ev->mods == TAM_MOD_CTRL) {
        editor_toggle_cursor_at(ed, loc.line, loc.col);
    } else if (ev->mods == 0) {
        editor_remove_all_cursors(ed);
        ed->sel.active = false;
        place_cursor(ed, loc);
        editor_ensure_cursor_visible(ed);
        if (in_text && !ed->prompt.active) ed->drag_view = v->id;
    }
    return true;
}
