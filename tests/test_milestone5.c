#include "actions.h"
#include "buffer.h"
#include "cursor.h"
#include "editor.h"
#include "pane.h"
#include "prompt.h"
#include "ported_buffer_fixtures.h"
#include "render.h"
#include "text.h"
#include "syntax.h"
#include "undo.h"

#include <tam.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define M5_CHECK(cond) do {                                             \
    if (!(cond)) {                                                      \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1);                                                        \
    }                                                                   \
} while (0)

static char *doc_join_lines(const editor_t *ed)
{
    size_t total = 0;
    for (size_t i = 0; i < ed->doc.count; i++) {
        total += ed->doc.lens[i] + (i + 1 < ed->doc.count ? 1 : 0);
    }
    char *buf = malloc(total + 1);
    M5_CHECK(buf != NULL);
    size_t pos = 0;
    for (size_t i = 0; i < ed->doc.count; i++) {
        if (ed->doc.lens[i] > 0) {
            memcpy(buf + pos, ed->doc.lines[i], ed->doc.lens[i]);
            pos += ed->doc.lens[i];
        }
        if (i + 1 < ed->doc.count) {
            buf[pos++] = '\n';
        }
    }
    buf[pos] = '\0';
    return buf;
}

static void load_text_into_editor(editor_t *ed, const char *text)
{
    ed->config.autoindent = false;
    ed->config.smartpaste = false;
    ed->config.tabstospaces = false;
    if (text && text[0] != '\0') {
        editor_raw_insert(ed, 0, 0, text, strlen(text));
    }
    undo_clear_stack(&ed->undo_stack);
    undo_clear_stack(&ed->redo_stack);
    ed->dirty = false;
}

typedef struct {
    ported_op_t op;
    size_t      idx;
} indexed_op_t;

static int cmp_op_desc(const void *a, const void *b)
{
    const indexed_op_t *ia = (const indexed_op_t *)a;
    const indexed_op_t *ib = (const indexed_op_t *)b;
    if (ia->op.start_line != ib->op.start_line) {
        return (ia->op.start_line > ib->op.start_line) ? -1 : 1;
    }
    if (ia->op.start_col != ib->op.start_col) {
        return (ia->op.start_col > ib->op.start_col) ? -1 : 1;
    }
    return (ia->idx > ib->idx) ? -1 : 1;
}

static void test_ported_buffer_corpus(void)
{
    for (size_t i = 0; i < PORTED_CASE_COUNT; i++) {
        const ported_case_t *tc = &k_ported_cases[i];
        editor_t ed;
        editor_init(&ed);
        load_text_into_editor(&ed, tc->before);

        char *initial = doc_join_lines(&ed);
        M5_CHECK(strcmp(initial, tc->before) == 0);
        free(initial);

        indexed_op_t *sorted = malloc(tc->op_count * sizeof(indexed_op_t));
        M5_CHECK(sorted != NULL);
        for (size_t j = 0; j < tc->op_count; j++) {
            sorted[j].op = tc->ops[j];
            sorted[j].idx = j;
        }
        qsort(sorted, tc->op_count, sizeof(indexed_op_t), cmp_op_desc);

        for (size_t j = 0; j < tc->op_count; j++) {
            const ported_op_t *op = &sorted[j].op;
            undo_begin_group(&ed);
            if (op->start_line != op->end_line || op->start_col != op->end_col) {
                ed.sel.active = true;
                ed.sel.anchor.line = op->start_line;
                ed.sel.anchor.col  = op->start_col;
                ed.sel.cursor.line = op->end_line;
                ed.sel.cursor.col  = op->end_col;
                ed.cx_line = op->end_line;
                ed.cx_col  = op->end_col;
                selection_delete(&ed);
            } else {
                ed.sel.active = false;
                ed.cx_line = op->start_line;
                ed.cx_col  = op->start_col;
            }
            if (op->text && op->text[0] != '\0') {
                editor_insert_text(&ed, op->text, strlen(op->text));
            }
            undo_end_group(&ed);
        }

        char *actual = doc_join_lines(&ed);
        if (strcmp(actual, tc->after) != 0) {
            fprintf(stderr, "Ported case %zu mismatch!\nExpected:\n%s\nActual:\n%s\n",
                    i, tc->after, actual);
            free(actual);
            free(sorted);
            editor_free(&ed);
            exit(1);
        }
        free(actual);

        while (editor_undo(&ed)) {
        }
        char *restored = doc_join_lines(&ed);
        M5_CHECK(strcmp(restored, tc->before) == 0);
        free(restored);

        free(sorted);
        editor_free(&ed);
    }
    printf("  [PASS] test_ported_buffer_corpus (%d cases)\n", PORTED_CASE_COUNT);
}

static void test_stress_large_file(void)
{
    editor_t ed;
    editor_init(&ed);
    ed.config.autoindent = false;

    const size_t n_lines = 50000;
    tam_str_t big = tam_str_new("");
    for (size_t i = 0; i < n_lines; i++) {
        char line[96];
        snprintf(line, sizeof(line), "int var_%zu = %zu; /* line %zu */\n", i, i * 2, i);
        big = tam_str_cat(big, line);
    }
    editor_insert_text(&ed, big, tam_str_len(big));
    tam_str_free(big);
    M5_CHECK(ed.doc.count >= n_lines);

    if (ed.active_view && ed.active_view->buf) {
        ed.active_view->buf->syntax_enabled = true;
        ed.active_view->buf->syntax_def = syntax_detect(
            "stress.c", NULL, (const char *const *)ed.doc.lines,
            ed.doc.lens, ed.doc.count, 100);
        M5_CHECK(ed.active_view->buf->syntax_def != NULL);
        buffer_syntax_update_to(ed.active_view->buf, 40);
    }

    ed.cx_line = 0; ed.cx_col = 0;
    editor_insert_text(&ed, "/* top */\n", 10);
    ed.cx_line = n_lines / 2; ed.cx_col = 0;
    editor_insert_text(&ed, "/* mid */\n", 10);
    ed.cx_line = ed.doc.count - 1; ed.cx_col = 0;
    editor_insert_text(&ed, "/* end */", 9);

    editor_layout(&ed, 40, 120);
    tam_tui_t *ui = tam_tui_open(&(tam_tui_options_t){.rows = 40, .cols = 120});
    M5_CHECK(ui != NULL && render_draw(&ed, ui) == 0);
    tam_tui_close(ui);

    M5_CHECK(editor_undo(&ed));
    M5_CHECK(editor_redo(&ed));

    editor_free(&ed);
    printf("  [PASS] test_stress_large_file (%zu lines)\n", n_lines);
}

static void test_stress_long_line(void)
{
    editor_t ed;
    editor_init(&ed);
    ed.config.softwrap = true;
    ed.config.wordwrap = true;

    tam_str_t line = tam_str_new("");
    for (int i = 0; i < 1000; i++) {
        line = tam_str_cat(line, "alpha_βγδ_omega ");
    }
    editor_insert_text(&ed, line, tam_str_len(line));
    M5_CHECK(ed.doc.lens[0] > 18000);

    size_t sublines = edit_softwrap_line_sublines(
        ed.doc.lines[0], ed.doc.lens[0], 80, 4, true);
    M5_CHECK(sublines >= 200);

    editor_layout(&ed, 24, 80);
    tam_tui_t *ui = tam_tui_open(&(tam_tui_options_t){.rows = 24, .cols = 80});
    M5_CHECK(ui != NULL && render_draw(&ed, ui) == 0);
    tam_tui_close(ui);

    tam_str_free(line);
    editor_free(&ed);
    printf("  [PASS] test_stress_long_line\n");
}

static void test_stress_many_cursors(void)
{
    editor_t ed;
    editor_init(&ed);
    ed.config.autoindent = false;

    const size_t n = 220;
    tam_str_t text = tam_str_new("");
    for (size_t i = 0; i < n; i++) {
        text = tam_str_cat(text, "item_\n");
    }
    editor_insert_text(&ed, text, tam_str_len(text));
    tam_str_free(text);
    undo_clear_stack(&ed.undo_stack);
    undo_clear_stack(&ed.redo_stack);

    ed.cx_line = 0;
    ed.cx_col = 5;
    for (size_t i = 1; i < n; i++) {
        editor_toggle_cursor_at(&ed, i, 5);
    }
    M5_CHECK(ed.extra_count == n - 1);

    editor_insert_text(&ed, "OK", 2);
    for (size_t i = 0; i < n; i++) {
        M5_CHECK(strcmp(ed.doc.lines[i], "item_OK") == 0);
    }

    editor_backspace(&ed);
    for (size_t i = 0; i < n; i++) {
        M5_CHECK(strcmp(ed.doc.lines[i], "item_O") == 0);
    }

    editor_remove_all_cursors(&ed);
    M5_CHECK(ed.extra_count == 0);

    editor_free(&ed);
    printf("  [PASS] test_stress_many_cursors (%zu cursors)\n", n);
}

static void test_stress_many_splits(void)
{
    editor_t ed;
    editor_init(&ed);

    for (int t = 0; t < 3; t++) {
        editor_add_tab(&ed, NULL);
    }
    M5_CHECK(ed.tabs.count == 4);

    for (int s = 0; s < 15; s++) {
        if (s % 2 == 0) {
            M5_CHECK(editor_vsplit(&ed, NULL));
        } else {
            M5_CHECK(editor_hsplit(&ed, NULL));
        }
    }

    editor_layout(&ed, 48, 160);
    tam_tui_t *ui = tam_tui_open(&(tam_tui_options_t){.rows = 48, .cols = 160});
    M5_CHECK(ui != NULL && render_draw(&ed, ui) == 0);
    tam_tui_close(ui);

    editor_free(&ed);
    printf("  [PASS] test_stress_many_splits (16 splits x 4 tabs)\n");
}

static void test_parity_ctrl_g_help(void)
{
    editor_t ed;
    editor_init(&ed);

    /* Ctrl+G opens help, pressing Ctrl+G again closes it */
    tam_key_event_t ev = {0};
    ev.type = TAM_KEY_CHAR;
    ev.codepoint = 'g';
    ev.mods = TAM_MOD_CTRL;
    M5_CHECK(actions_handle_key(&ed, &ev, 24));
    M5_CHECK(ed.active_view != NULL && ed.active_view->buf != NULL && ed.active_view->buf->scratch);

    M5_CHECK(actions_handle_key(&ed, &ev, 24));
    M5_CHECK(ed.active_view != NULL && ed.active_view->buf != NULL && !ed.active_view->buf->scratch);

    /* Ctrl+G opens help, Esc closes it */
    M5_CHECK(actions_handle_key(&ed, &ev, 24));
    M5_CHECK(ed.active_view != NULL && ed.active_view->buf != NULL && ed.active_view->buf->scratch);
    tam_key_event_t esc = {.type = TAM_KEY_ESC, .codepoint = 0, .mods = 0};
    M5_CHECK(actions_handle_key(&ed, &esc, 24));
    M5_CHECK(ed.active_view != NULL && ed.active_view->buf != NULL && !ed.active_view->buf->scratch);

    /* Guidance lists the canonical action names. */
    M5_CHECK(actions_handle_key(&ed, &ev, 24));
    M5_CHECK(ed.active_view != NULL && ed.active_view->buf != NULL && ed.active_view->buf->scratch);
    bool found_multi = false;
    for (size_t i = 0; i < ed.doc.count; i++) {
        if (strstr(ed.doc.lines[i], "spawn-multi-cursor") != NULL) {
            found_multi = true;
            break;
        }
    }
    M5_CHECK(found_multi);

    /* The shared Guide hint is visible and clickable in the last row. */
    editor_layout(&ed, 24, 80);
    ed.ui = tam_tui_open(&(tam_tui_options_t){.rows = 24, .cols = 80});
    M5_CHECK(ed.ui != NULL && actions_ui_init(&ed));
    M5_CHECK(render_draw(&ed, ed.ui) == 0);
    tam_tui_hit_t hit;
    M5_CHECK(tam_tui_hit(ed.ui, 23, 1, &hit) &&
             hit.kind == TAM_TUI_HIT_ACTION && strcmp(hit.action, "guidance") == 0);
    tam_tui_close(ed.ui);
    actions_ui_free(&ed);
    ed.ui = NULL;

    editor_free(&ed);
    printf("  [PASS] test_parity_ctrl_g_help\n");
}

static void editor_key(editor_t *ed, tam_key_type_t type, uint32_t ch, unsigned mods)
{
    tam_key_event_t event = {.type = type, .codepoint = ch, .mods = mods};
    if (ed->prompt.active) prompt_handle_key(ed, &event);
    else actions_handle_key(ed, &event, 24);
}

static void test_standard_actions(void)
{
    editor_t ed;
    editor_init(&ed);
    keybinds_free(ed.keybindings);
    ed.keybindings = NULL;
    const char *map[] = {
        "select-all", NULL, "copy", "close", "execute", "find", "guidance",
        NULL, NULL, NULL, "kill-line", "clear-screen", NULL, "new", "open",
        NULL, "quit", "replace", "save", NULL, "update", "paste", NULL,
        "cut", "redo", "undo",
    };
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        tam_key_event_t event = {.type = TAM_KEY_CHAR, .codepoint = 'a' + i, .mods = TAM_MOD_CTRL};
        const char *name = actions_lookup_key_description(&ed, &event);
        M5_CHECK(map[i] ? name && strcmp(name, map[i]) == 0 : name == NULL);
    }
    tam_key_type_t key;
    uint32_t ch;
    unsigned mods;
    M5_CHECK(keybind_parse_string("Ctrl+F", &key, &ch, &mods));
    M5_CHECK(key == TAM_KEY_CHAR && ch == 'f' && mods == TAM_MOD_CTRL);
    M5_CHECK(keybind_parse_string("Alt+Shift+J", &key, &ch, &mods));
    M5_CHECK(key == TAM_KEY_CHAR && ch == 'J' && mods == TAM_MOD_ALT);
    M5_CHECK(keybind_parse_string("Ctrl-Left", &key, &ch, &mods));
    M5_CHECK(key == TAM_KEY_LEFT && mods == TAM_MOD_CTRL);

    editor_key(&ed, TAM_KEY_CHAR, 'e', TAM_MOD_CTRL);
    for (const char *text = "ruler"; *text; text++) editor_key(&ed, TAM_KEY_CHAR, *text, 0);
    M5_CHECK(strcmp(prompt_palette_match(&ed.prompt), "toggle-ruler") == 0);
    bool ruler = ed.config.ruler;
    editor_key(&ed, TAM_KEY_ENTER, 0, 0);
    M5_CHECK(ed.config.ruler != ruler);

    editor_insert_text(&ed, "unsaved", 7);
    M5_CHECK(editor_vsplit(&ed, NULL));
    editor_key(&ed, TAM_KEY_CHAR, 'd', TAM_MOD_CTRL);
    M5_CHECK(!ed.prompt.active && !strcmp(ed.doc.lines[0], "unsaved"));
    editor_key(&ed, TAM_KEY_CHAR, 'd', TAM_MOD_CTRL);
    M5_CHECK(ed.prompt.kind == PROMPT_CONFIRM_CLOSE);
    editor_key(&ed, TAM_KEY_ESC, 0, 0);
    M5_CHECK(!strcmp(ed.doc.lines[0], "unsaved"));

    editor_key(&ed, TAM_KEY_CHAR, 'n', TAM_MOD_CTRL);
    M5_CHECK(ed.tabs.count == 2 && !ed.dirty);
    editor_key(&ed, TAM_KEY_CHAR, 'q', TAM_MOD_CTRL);
    M5_CHECK(ed.running && ed.prompt.kind == PROMPT_DISCARD_QUIT);
    editor_key(&ed, TAM_KEY_ESC, 0, 0);
    editor_key(&ed, TAM_KEY_CHAR, 'd', TAM_MOD_CTRL);
    M5_CHECK(ed.tabs.count == 1 && ed.dirty && ed.running);
    editor_key(&ed, TAM_KEY_CHAR, 'd', TAM_MOD_CTRL);
    editor_key(&ed, TAM_KEY_CHAR, 'y', 0);
    M5_CHECK(ed.tabs.count == 1 && !ed.dirty && ed.doc.lens[0] == 0);

    editor_key(&ed, TAM_KEY_CHAR, 'f', TAM_MOD_CTRL);
    editor_key(&ed, TAM_KEY_CHAR, 'a', 0);
    editor_key(&ed, TAM_KEY_CHAR, 'a', TAM_MOD_CTRL);
    editor_key(&ed, TAM_KEY_CHAR, 'b', 0);
    M5_CHECK(!strcmp(ed.prompt.buf, "b"));
    editor_key(&ed, TAM_KEY_CHAR, 'z', TAM_MOD_CTRL);
    M5_CHECK(!strcmp(ed.prompt.buf, "a"));
    editor_key(&ed, TAM_KEY_CHAR, 'g', TAM_MOD_CTRL);
    M5_CHECK(strstr(ed.message, "Escape") && ed.prompt.kind == PROMPT_FIND);
    editor_key(&ed, TAM_KEY_ESC, 0, 0);
    editor_key(&ed, TAM_KEY_CHAR, 'r', TAM_MOD_CTRL);
    M5_CHECK(ed.prompt.active && !strcmp(ed.prompt.buf, "replace "));
    editor_key(&ed, TAM_KEY_ESC, 0, 0);

    char path[] = "/tmp/tam-edit-reload.XXXXXX";
    int fd = mkstemp(path);
    M5_CHECK(fd >= 0);
    M5_CHECK(write(fd, "from disk", 9) == 9);
    M5_CHECK(close(fd) == 0);
    M5_CHECK(editor_load(&ed, path));
    editor_insert_text(&ed, "dirty ", 6);
    editor_key(&ed, TAM_KEY_CHAR, 'u', TAM_MOD_CTRL);
    M5_CHECK(ed.prompt.kind == PROMPT_CONFIRM_RELOAD);
    editor_key(&ed, TAM_KEY_ESC, 0, 0);
    M5_CHECK(!strcmp(ed.doc.lines[0], "dirty from disk"));
    editor_key(&ed, TAM_KEY_CHAR, 'u', TAM_MOD_CTRL);
    editor_key(&ed, TAM_KEY_CHAR, 'y', 0);
    M5_CHECK(!ed.dirty && !strcmp(ed.doc.lines[0], "from disk"));
    M5_CHECK(unlink(path) == 0);

    editor_free(&ed);
    printf("  [PASS] Standard action map, palette, prompts, and dirty close/reload/quit\n");
}

int run_milestone5_tests(void)
{
    printf("\n=== Milestone 5: Stabilization, Ported Corpus & Stress Tests ===\n");
    test_ported_buffer_corpus();
    test_stress_large_file();
    test_stress_long_line();
    test_stress_many_cursors();
    test_stress_many_splits();
    test_parity_ctrl_g_help();
    test_standard_actions();
    printf("All Milestone 5 tests passed.\n");
    return 0;
}
