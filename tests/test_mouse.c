#include "buffer.h"
#include "clipboard.h"
#include "cursor.h"
#include "editor.h"
#include "mouse.h"
#include "pane.h"
#include "prompt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond) do {                                                \
    if (!(cond)) {                                                      \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1);                                                        \
    }                                                                   \
} while (0)

/* A 40 by 12 terminal: rows 1 to 9 hold text, and without a ruler text
 * column 0 is terminal column 1. */
enum { ROWS = 12, COLS = 40, TEXT_ROWS = 9 };

static void start(editor_t *ed, const char *text)
{
    editor_init(ed);
    config_init_defaults(&ed->config); /* not the settings of whoever runs this */
    ed->active_view->softwrap = false;
    ed->config.ruler = false;
    ed->config.tabbar = TABBAR_OFF;
    editor_raw_insert(ed, 0, 0, text, strlen(text));
    editor_layout(ed, ROWS, COLS);
}

static bool mouse(editor_t *ed, int button, int x, int y, bool motion, bool release)
{
    tam_key_event_t ev = {.type = TAM_KEY_MOUSE, .button = button, .col = x,
                          .row = y, .motion = motion, .release = release};
    bool drawn = mouse_handle_event(ed, &ev);
    editor_layout(ed, ROWS, COLS); /* as every redraw does */
    return drawn;
}

static void press(editor_t *ed, int x, int y) { mouse(ed, TAM_MOUSE_LEFT, x, y, false, false); }
static void drag(editor_t *ed, int x, int y) { mouse(ed, TAM_MOUSE_LEFT, x, y, true, false); }
static void release(editor_t *ed, int x, int y) { mouse(ed, TAM_MOUSE_LEFT, x, y, false, true); }

static bool selected(const editor_t *ed, const char *want)
{
    size_t len = 0;
    char *text = selection_get_text(ed, &len);
    bool same = text != NULL && len == strlen(want) && memcmp(text, want, len) == 0;
    if (!same) fprintf(stderr, "selected '%s', wanted '%s'\n", text ? text : "", want);
    free(text);
    return same;
}

/* 50 lines, "line00" to "line49". */
static void start_long(editor_t *ed)
{
    char text[512] = "";
    for (int i = 0; i < 50; i++)
        snprintf(text + strlen(text), sizeof(text) - strlen(text), "%sline%02d",
                 i ? "\n" : "", i);
    start(ed, text);
}

static void test_basic(void)
{
    editor_t ed;
    start(&ed, "alpha beta\ngamma delta");

    press(&ed, 7, 1);
    CHECK(!ed.sel.active && ed.cx_line == 0 && ed.cx_col == 6);
    drag(&ed, 11, 1);
    CHECK(selected(&ed, "beta"));
    drag(&ed, 6, 2);
    CHECK(selected(&ed, "beta\ngamma"));
    release(&ed, 6, 2);
    CHECK(selected(&ed, "beta\ngamma"));
    drag(&ed, 1, 1); /* no button press began this one */
    CHECK(selected(&ed, "beta\ngamma"));

    /* Backwards, then back to the start, then on again. */
    press(&ed, 6, 2);
    drag(&ed, 7, 1);
    CHECK(selected(&ed, "beta\ngamma"));
    drag(&ed, 6, 2);
    CHECK(!ed.sel.active);
    drag(&ed, 1, 2);
    CHECK(selected(&ed, "gamma"));
    release(&ed, 1, 2);

    /* What is dragged over can be replaced, and a click selects nothing. */
    editor_insert_text(&ed, "G", 1);
    CHECK(strcmp(ed.doc.lines[1], "G delta") == 0);
    press(&ed, 3, 1);
    release(&ed, 3, 1);
    CHECK(!ed.sel.active);

    /* A drag needs the left button and no open prompt. */
    mouse(&ed, TAM_MOUSE_RIGHT, 1, 1, false, false);
    mouse(&ed, TAM_MOUSE_RIGHT, 5, 1, true, false);
    CHECK(!ed.sel.active);
    ed.prompt.active = true;
    press(&ed, 1, 1);
    drag(&ed, 5, 1);
    CHECK(!ed.sel.active);
    ed.prompt.active = false;

    /* The status line places the cursor but begins no drag. */
    press(&ed, 1, TEXT_ROWS + 1);
    drag(&ed, 5, 1);
    CHECK(!ed.sel.active);
    editor_free(&ed);
}

static void test_cells(void)
{
    editor_t ed;
    start(&ed, "\tab\n\xe6\xbc\xa2\xe5\xad\x97z");
    press(&ed, 5, 1); /* a tab is four cells */
    drag(&ed, 7, 1);
    CHECK(selected(&ed, "ab"));
    release(&ed, 7, 1);
    press(&ed, 3, 2); /* two wide letters, two cells each */
    drag(&ed, 5, 2);
    CHECK(selected(&ed, "\xe5\xad\x97"));
    editor_free(&ed);

    /* With the ruler, a drag into the numbers stops at the line start. */
    start(&ed, "alpha");
    ed.config.ruler = true;
    press(&ed, 8, 1);
    drag(&ed, 1, 1);
    CHECK(selected(&ed, "alp"));
    editor_free(&ed);
}

static void test_edges(void)
{
    editor_t ed;
    start_long(&ed);

    /* The scroll margin does not move the text under a click or a drag. */
    press(&ed, 1, TEXT_ROWS);
    CHECK(ed.cx_line == 8 && ed.top_line == 0);
    release(&ed, 1, TEXT_ROWS);
    CHECK(ed.top_line == 0);
    cursor_move(&ed, 1, 0, false);
    editor_layout(&ed, ROWS, COLS);
    CHECK(ed.top_line == 3); /* back once the cursor moves on */

    /* Below the text, each motion brings in one more line. */
    press(&ed, 1, 5);
    CHECK(ed.cx_line == 7 && ed.top_line == 3);
    drag(&ed, 1, TEXT_ROWS + 1);
    CHECK(ed.cx_line == 12 && ed.top_line == 4);
    drag(&ed, 2, TEXT_ROWS + 3);
    CHECK(ed.cx_line == 13 && ed.top_line == 5);
    CHECK(ed.sel.anchor.line == 7);

    /* The wheel scrolls during a drag and keeps the selection. */
    mouse(&ed, TAM_MOUSE_WHEEL_DOWN, 1, 5, false, false);
    CHECK(ed.sel.active && ed.sel.anchor.line == 7 && ed.cx_line == 16);
    release(&ed, 1, 5);

    /* Upward: the first row is reached, then scrolls. */
    size_t top = ed.top_line;
    press(&ed, 1, 4);
    drag(&ed, 1, 1);
    CHECK(ed.cx_line == top && ed.top_line == top);
    drag(&ed, 2, 1);
    CHECK(ed.cx_line == top - 1 && ed.top_line == top - 1);
    release(&ed, 2, 1);

    /* A drag along the first row selects there and does not scroll. */
    top = ed.top_line;
    press(&ed, 1, 1);
    drag(&ed, 3, 1);
    drag(&ed, 5, 1);
    CHECK(ed.top_line == top && selected(&ed, "line"));
    editor_free(&ed);

    /* The last column scrolls a long line sideways, and the other way. */
    char line[101];
    memset(line, 'x', 100);
    line[100] = '\0';
    start(&ed, line);
    press(&ed, 30, 1);
    drag(&ed, COLS, 1);
    drag(&ed, COLS, 1);
    CHECK(ed.cx_col == 41 && ed.left_col == 2);
    editor_free(&ed);
}

static void test_wrap(void)
{
    editor_t ed;
    char text[64];
    memset(text, 'a', 40);
    memset(text + 40, 'b', 10);
    memcpy(text + 50, "\nnext line", 11);
    start(&ed, text);
    ed.active_view->softwrap = true;
    editor_layout(&ed, ROWS, COLS);

    press(&ed, 1, 2); /* the second row of line 0 */
    CHECK(ed.cx_line == 0 && ed.cx_col == 40);
    drag(&ed, 5, 3); /* line 1 */
    CHECK(selected(&ed, "bbbbbbbbbb\nnext"));
    release(&ed, 5, 3);
    press(&ed, 1, 3);
    CHECK(ed.cx_line == 1 && ed.cx_col == 0);
    drag(&ed, 6, 2);
    CHECK(selected(&ed, "bbbbb\n"));
    editor_free(&ed);
}

static void test_splits(void)
{
    editor_t ed;
    start_long(&ed);
    CHECK(editor_vsplit(&ed, NULL));
    editor_layout(&ed, ROWS, COLS);
    view_t *left = ed.tabs.tabs[ed.tabs.active]->root->child1->view;
    view_t *right = ed.tabs.tabs[ed.tabs.active]->root->child2->view;

    press(&ed, 1, 1);
    CHECK(ed.active_view == left);
    drag(&ed, right->x + 3, 2); /* over the other split */
    CHECK(ed.active_view == left && selected(&ed, "line00\nline01"));
    release(&ed, right->x + 3, 2);
    CHECK(ed.active_view == left);

    /* A split that is no longer active ends its drag. */
    press(&ed, 1, 1);
    CHECK(editor_next_split(&ed));
    drag(&ed, 5, 3);
    CHECK(ed.active_view == right && !ed.sel.active);
    editor_free(&ed);

    /* A press on the tab bar begins no drag. */
    start(&ed, "alpha beta");
    ed.config.tabbar = TABBAR_ON;
    editor_layout(&ed, ROWS, COLS);
    press(&ed, 2, 1);
    drag(&ed, 5, 2);
    CHECK(!ed.sel.active);
    press(&ed, 1, 2);
    drag(&ed, 6, 1); /* up into the tab bar */
    CHECK(selected(&ed, "alpha"));
    editor_free(&ed);
}

static void right(editor_t *ed, int x, int y) { mouse(ed, TAM_MOUSE_RIGHT, x, y, false, false); }

static bool line_is(const editor_t *ed, size_t line, const char *want)
{
    const edit_doc_t *doc = &ed->active_view->buf->doc;
    bool same = line < doc->count && doc->lens[line] == strlen(want) &&
                memcmp(doc->lines[line], want, doc->lens[line]) == 0;
    if (!same) fprintf(stderr, "line %zu is not '%s'\n", line, want);
    return same;
}

static void test_right_click(void)
{
    /* The clipboard of whoever runs this stays out of it. */
    unsetenv("WAYLAND_DISPLAY");
    unsetenv("DISPLAY");
    CHECK(clipboard_set("XY", 2, -1));

    editor_t ed;
    start(&ed, "alpha beta\ngamma");

    /* One click pastes once, at the text cursor and not at the pointer. */
    press(&ed, 3, 1);
    release(&ed, 3, 1);
    right(&ed, 4, 2);
    mouse(&ed, TAM_MOUSE_RIGHT, 8, 2, true, false);
    mouse(&ed, TAM_MOUSE_RIGHT, 8, 2, false, true);
    CHECK(line_is(&ed, 0, "alXYpha beta") && line_is(&ed, 1, "gamma"));
    CHECK(ed.cx_line == 0 && ed.cx_col == 4 && !ed.sel.active);

    /* It replaces a selection. */
    press(&ed, 1, 2);
    drag(&ed, 6, 2);
    release(&ed, 6, 2);
    right(&ed, 1, 1);
    CHECK(line_is(&ed, 1, "XY"));

    /* A modified right click does nothing. */
    tam_key_event_t ev = {.type = TAM_KEY_MOUSE, .button = TAM_MOUSE_RIGHT,
                          .col = 1, .row = 1, .mods = TAM_MOD_CTRL};
    CHECK(!mouse_handle_event(&ed, &ev));
    CHECK(line_is(&ed, 1, "XY"));

    /* A read-only buffer stays as it was, and says why. */
    ed.active_view->buf->readonly = true;
    right(&ed, 1, 1);
    CHECK(line_is(&ed, 1, "XY") && strcmp(ed.message, "Pasted") != 0 && ed.message[0]);
    ed.active_view->buf->readonly = false;

    /* An open prompt takes the paste, wherever the click is. */
    prompt_open_find(&ed);
    right(&ed, 1, ROWS);
    CHECK(strcmp(ed.prompt.buf, "XY") == 0 && line_is(&ed, 1, "XY"));
    editor_free(&ed);

    /* The tab bar takes no paste. */
    start(&ed, "alpha");
    ed.config.tabbar = TABBAR_ON;
    editor_layout(&ed, ROWS, COLS);
    right(&ed, 2, 1);
    CHECK(line_is(&ed, 0, "alpha"));
    editor_free(&ed);

    /* In another split it pastes at that split's cursor. */
    start_long(&ed);
    CHECK(editor_vsplit(&ed, NULL));
    editor_layout(&ed, ROWS, COLS);
    view_t *left = ed.tabs.tabs[ed.tabs.active]->root->child1->view;
    view_t *other = ed.tabs.tabs[ed.tabs.active]->root->child2->view;
    press(&ed, other->x + 3, 3);
    release(&ed, other->x + 3, 3);
    press(&ed, 1, 1);
    release(&ed, 1, 1);
    CHECK(ed.active_view == left);
    right(&ed, other->x + 1, 1);
    CHECK(ed.active_view == other);
    CHECK(line_is(&ed, 2, "liXYne02") && line_is(&ed, 0, "line00"));
    editor_free(&ed);
    clipboard_free();
}

int run_mouse_tests(void)
{
    printf("\n=== Mouse ===\n");
    test_right_click();
    printf("  [PASS] Right click pastes\n");
    test_basic();
    printf("  [PASS] Click and drag selection\n");
    test_cells();
    printf("  [PASS] Tabs, wide letters and the ruler\n");
    test_edges();
    printf("  [PASS] Edges, scroll margin and the wheel\n");
    test_wrap();
    printf("  [PASS] Soft wrap\n");
    test_splits();
    printf("  [PASS] Splits and the tab bar\n");
    return 0;
}
