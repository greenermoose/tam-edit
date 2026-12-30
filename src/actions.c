#include "actions.h"
#include "buffer.h"
#include "clipboard.h"
#include "cursor.h"
#include "prompt.h"
#include "undo.h"

#include <tam.h>
#include <tam_uni.h>

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* -------------------------------------------------------------------------- */
/* Action Implementations                                                     */
/* -------------------------------------------------------------------------- */

static void act_cursor_up(editor_t *ed)    { cursor_move(ed, 0, -1, ed->mark); }
static void act_cursor_down(editor_t *ed)  { cursor_move(ed, 0, 1, ed->mark); }
static void act_cursor_left(editor_t *ed)  { cursor_move(ed, -1, 0, ed->mark); }
static void act_cursor_right(editor_t *ed) { cursor_move(ed, 1, 0, ed->mark); }

static void act_select_up(editor_t *ed)    { cursor_move(ed, 0, -1, true); }
static void act_select_down(editor_t *ed)  { cursor_move(ed, 0, 1, true); }
static void act_select_left(editor_t *ed)  { cursor_move(ed, -1, 0, true); }
static void act_select_right(editor_t *ed) { cursor_move(ed, 1, 0, true); }

static void act_word_left(editor_t *ed)        { cursor_word_left(ed, ed->mark); }
static void act_word_right(editor_t *ed)       { cursor_word_right(ed, ed->mark); }
static void act_select_word_left(editor_t *ed)  { cursor_word_left(ed, true); }
static void act_select_word_right(editor_t *ed) { cursor_word_right(ed, true); }

static void act_start_of_text_toggle(editor_t *ed) { cursor_home(ed, ed->mark); }
static void act_select_to_start_of_text(editor_t *ed) { cursor_home(ed, true); }
static void act_end_of_line(editor_t *ed) { cursor_end(ed, ed->mark); }
static void act_select_to_end_of_line(editor_t *ed) { cursor_end(ed, true); }

static void act_cursor_start(editor_t *ed) { cursor_start(ed, ed->mark); }
static void act_cursor_end(editor_t *ed)   { cursor_end_doc(ed, ed->mark); }
static void act_select_to_start(editor_t *ed) { cursor_start(ed, true); }
static void act_select_to_end(editor_t *ed)   { cursor_end_doc(ed, true); }

static int page_height(const editor_t *ed)
{
    return ed->active_view != NULL && ed->active_view->h > 0
               ? ed->active_view->h : 24;
}

static void act_cursor_page_up(editor_t *ed)   { cursor_page(ed, -1, page_height(ed), ed->mark); }
static void act_cursor_page_down(editor_t *ed) { cursor_page(ed, 1, page_height(ed), ed->mark); }
static void act_select_page_up(editor_t *ed)   { cursor_page(ed, -1, page_height(ed), true); }
static void act_select_page_down(editor_t *ed) { cursor_page(ed, 1, page_height(ed), true); }

static void act_select_all(editor_t *ed) { cursor_select_all(ed); }
static void act_deselect(editor_t *ed)   { ed->mark = false; cursor_deselect(ed); }

static void act_insert_newline(editor_t *ed) { ed->mark = false; editor_insert_newline(ed); }
static void act_insert_tab(editor_t *ed)     { ed->mark = false; editor_insert_tab(ed); }
static void act_backspace(editor_t *ed)      { ed->mark = false; editor_backspace(ed); }
static void act_delete(editor_t *ed)         { ed->mark = false; editor_delete(ed); }

static void act_delete_word_left(editor_t *ed) { ed->mark = false; editor_delete_word_left(ed); }

static bool selection_has_text(selection_t sel)
{
    return sel.active && (sel.anchor.line != sel.cursor.line ||
                          sel.anchor.col != sel.cursor.col);
}

static bool clipboard_from_buffer(editor_t *ed, bool *selected)
{
    tam_str_t joined = tam_str_new("");
    if (!joined) return false;
    const char *newline = ed->crlf ? "\r\n" : "\n";
    bool ok = true;
    *selected = false;
    editor_t cursor = *ed;
    for (size_t i = 0; i <= ed->extra_count; i++) {
        if (i > 0) cursor.sel = ed->extra_cursors[i - 1].sel;
        if (!selection_has_text(cursor.sel)) continue;
        size_t len;
        char *text = selection_get_text(&cursor, &len);
        tam_str_t next = *selected ? tam_str_cat(joined, newline) : joined;
        if (next) joined = next;
        ok = text && next;
        if (ok) {
            next = tam_str_cat_len(joined, text, len);
            if (next) joined = next;
            ok = next != NULL;
        }
        free(text);
        if (!ok) break;
        *selected = true;
    }
    if (ok && !*selected && ed->cx_line < ed->doc.count) {
        tam_str_t next = tam_str_cat_len(joined, ed->doc.lines[ed->cx_line],
                                         ed->doc.lens[ed->cx_line]);
        if (next) {
            joined = next;
            next = tam_str_cat(joined, newline);
            if (next) joined = next;
        }
        ok = next != NULL;
    }
    if (ok) ok = clipboard_set(joined, tam_str_len(joined), ed->tty_out_fd);
    tam_str_free(joined);
    return ok;
}

static void act_copy(editor_t *ed)
{
    bool selected;
    if (clipboard_from_buffer(ed, &selected))
        editor_set_message(ed, selected ? "Copied selection" : "Copied line");
}

static void act_cut(editor_t *ed)
{
    if (ed->active_view && ed->active_view->buf && ed->active_view->buf->readonly) {
        editor_set_message(ed, "Buffer is read-only");
        return;
    }

    bool selected;
    if (!clipboard_from_buffer(ed, &selected)) return;
    ed->mark = false;
    if (selected) {
        editor_delete_selections(ed);
    } else {
        cursor_deselect(ed);
        editor_delete_line(ed);
    }
    editor_set_message(ed, selected ? "Cut selection" : "Cut line");
}

static void act_paste(editor_t *ed)
{
    if (ed->window != NULL) {
        ed->window->paste(ed->window->ctx);
        return;
    }
    size_t len = 0;
    char *text = clipboard_get(&len);
    editor_paste(ed, text, len);
    free(text);
}

static void act_duplicate_line(editor_t *ed) { editor_duplicate(ed); }
static void act_delete_line(editor_t *ed)    { editor_delete_line(ed); }
static void act_move_lines_up(editor_t *ed)  { editor_move_lines(ed, -1); }
static void act_move_lines_down(editor_t *ed){ editor_move_lines(ed, 1); }

static void act_undo(editor_t *ed) { ed->mark = false; editor_undo(ed); }
static void act_redo(editor_t *ed) { ed->mark = false; editor_redo(ed); }

static void act_save(editor_t *ed)
{
    if (ed->path == NULL || ed->path[0] == '\0') {
        prompt_open_save_as(ed);
    } else {
        char err[192] = "";
        editor_save_configured(ed, err, sizeof(err));
    }
}

static void act_save_as(editor_t *ed)
{
    prompt_open_save_as(ed);
}

static void act_open_file(editor_t *ed)
{
    prompt_open_command_prefill(ed, "open ");
}

static void act_quit(editor_t *ed)
{
    bool dirty = ed->dirty;
    for (size_t i = 0; i < ed->tabs.count; i++) dirty |= tab_is_dirty(ed->tabs.tabs[i]);
    if (dirty) {
        prompt_open_discard_quit(ed);
        return;
    }
    ed->running = false;
}

static void act_quit_all(editor_t *ed)
{
    bool any_dirty = false;
    for (size_t i = 0; i < ed->tabs.count; i++) {
        if (tab_is_dirty(ed->tabs.tabs[i])) any_dirty = true;
    }
    if (any_dirty || ed->dirty) {
        prompt_open_quit_confirm(ed);
        return;
    }
    ed->running = false;
}

static void act_command_mode(editor_t *ed) { prompt_open_palette(ed); }
static void act_goto(editor_t *ed)         { prompt_open_goto(ed); }
static void act_find(editor_t *ed)         { prompt_open_find(ed); }
static void act_find_literal(editor_t *ed) { prompt_open_find_literal(ed); }
static void act_find_next(editor_t *ed)    { search_find_next(ed); }
static void act_find_prev(editor_t *ed)    { search_find_prev(ed); }
static void act_run_shell(editor_t *ed)    { prompt_open_shell(ed); }
static void act_shell_mode(editor_t *ed)
{
    if (!ed->tty) {
        prompt_open_shell(ed);
        return;
    }
    int rc = shell_run_interactive(ed->tty, NULL, false, true);
    tam_tui_invalidate(ed->ui);
    editor_set_message(ed, "Shell exited (%d)", rc);
}
static bool is_help_view(const view_t *v)
{
    return v != NULL && v->buf != NULL && v->buf->scratch &&
           v->buf->path != NULL && strncmp(v->buf->path, "help:", 5) == 0;
}

static bool close_help_view(editor_t *ed, view_t *v)
{
    if (!ed || !is_help_view(v) || ed->tabs.count == 0) return false;
    tab_t *cur_tab = ed->tabs.tabs[ed->tabs.active];
    pane_node_t *node = pane_find_view(cur_tab->root, v);
    if (node == NULL) return false;
    if (node != cur_tab->root) {
        if (v == ed->active_view) {
            view_t *next_v = pane_next_view(cur_tab->root, v);
            if (next_v != NULL && next_v != v) {
                editor_set_active_view(ed, next_v);
            } else {
                ed->active_view = NULL;
            }
        }
        pane_close(cur_tab->root, node, &cur_tab->root);
        return true;
    }
    if (ed->tabs.count > 1) {
        return editor_close_tab(ed);
    }
    return false;
}

static view_t *find_help_view_in_node(pane_node_t *n)
{
    if (!n) return NULL;
    if (n->view != NULL) {
        return is_help_view(n->view) ? n->view : NULL;
    }
    view_t *c1 = find_help_view_in_node(n->child1);
    return c1 ? c1 : find_help_view_in_node(n->child2);
}

static void act_toggle_help(editor_t *ed)
{
    if (is_help_view(ed->active_view)) {
        if (close_help_view(ed, ed->active_view)) return;
    }
    if (ed->tabs.count > 0 && ed->tabs.active < ed->tabs.count) {
        view_t *hv = find_help_view_in_node(ed->tabs.tabs[ed->tabs.active]->root);
        if (hv != NULL && close_help_view(ed, hv)) return;
    }
    prompt_execute_command(ed, "help");
}
static void act_toggle_key_menu(editor_t *ed) { actions_open_keybindings_help(ed); }
static void act_toggle_overwrite(editor_t *ed)
{
    ed->config.overwrite = !ed->config.overwrite;
    editor_set_message(ed, "Overwrite mode %s", ed->config.overwrite ? "on" : "off");
}

static void act_spawn_cursor(editor_t *ed)        { editor_spawn_cursor_match(ed, false); }
static void act_skip_cursor(editor_t *ed)         { editor_spawn_cursor_match(ed, true); }
static void act_spawn_cursor_up(editor_t *ed)     { editor_spawn_cursor_dir(ed, -1); }
static void act_spawn_cursor_down(editor_t *ed)   { editor_spawn_cursor_dir(ed, 1); }
static void act_spawn_cursor_select(editor_t *ed) { editor_spawn_cursors_on_selection(ed); }
static void act_remove_cursor(editor_t *ed)       { editor_remove_last_cursor(ed); }
static void act_remove_all_cursors(editor_t *ed)  { editor_remove_all_cursors(ed); }

/* Milestone 2 Action implementations */
static void act_vsplit(editor_t *ed)          { editor_vsplit(ed, NULL); }
static void act_hsplit(editor_t *ed)          { editor_hsplit(ed, NULL); }
static void act_next_split(editor_t *ed)      { editor_next_split(ed); }
static void act_prev_split(editor_t *ed)      { editor_prev_split(ed); }
static void act_unsplit(editor_t *ed)         { editor_unsplit(ed); }
static void act_add_tab(editor_t *ed)         { editor_add_tab(ed, NULL); }
static void act_next_tab(editor_t *ed)        { editor_next_tab(ed); }
static void act_prev_tab(editor_t *ed)        { editor_prev_tab(ed); }
void actions_select_tab(editor_t *ed, size_t index)
{
    if (index >= ed->tabs.count) return;
    ed->tabs.active = index;
    editor_set_active_view(ed, ed->tabs.tabs[index]->active_view);
}
static void act_first_tab(editor_t *ed)
{
    if (ed->tabs.count > 0) {
        ed->tabs.active = 0;
        editor_set_active_view(ed, ed->tabs.tabs[0]->active_view);
    }
}
static void act_last_tab(editor_t *ed)
{
    if (ed->tabs.count > 0) {
        ed->tabs.active = ed->tabs.count - 1;
        editor_set_active_view(ed, ed->tabs.tabs[ed->tabs.count - 1]->active_view);
    }
}
static void act_toggle_softwrap(editor_t *ed)
{
    if (ed->active_view) {
        ed->active_view->softwrap = !ed->active_view->softwrap;
        editor_set_message(ed, "Softwrap toggled %s", ed->active_view->softwrap ? "on" : "off");
    }
}
static void act_toggle_ruler(editor_t *ed)
{
    ed->config.ruler = !ed->config.ruler;
    editor_set_message(ed, "Ruler toggled %s", ed->config.ruler ? "on" : "off");
}

static void act_close(editor_t *ed) { editor_close_current(ed, false); }
static void act_update(editor_t *ed)
{
    if (!ed->active_view || ed->active_view->buf->scratch || !ed->path || !*ed->path) return;
    if (ed->dirty) prompt_open_confirm_reload(ed, ed->path, true);
    else editor_reopen(ed, NULL);
}
static void act_replace(editor_t *ed)
{
    if (ed->active_view && !ed->active_view->buf->readonly)
        prompt_open_command_prefill(ed, "replace ");
}
static void act_redraw(editor_t *ed) { ed->force_redraw = true; }
static void act_prompt(editor_t *ed) { prompt_open_command(ed); }
static void act_delete_word_right(editor_t *ed) { ed->mark = false; editor_delete_word_right(ed); }
static void act_line_start(editor_t *ed) { cursor_line_start(ed, ed->mark); }
static void act_select_line_start(editor_t *ed) { cursor_line_start(ed, true); }
static void act_toggle_mark(editor_t *ed)
{
    ed->mark = !ed->mark;
    cursor_deselect(ed);
    editor_set_message(ed, ed->mark ? "Mark set" : "Mark cleared");
}
static void act_cancel(editor_t *ed)
{
    ed->mark = false;
    if (close_help_view(ed, ed->active_view)) return;
    if (ed->extra_count) editor_remove_all_cursors(ed);
    cursor_deselect(ed);
}
static void act_kill_line(editor_t *ed)
{
    if (ed->active_view && ed->active_view->buf->readonly) return;
    ed->mark = false;
    cursor_deselect(ed);
    editor_delete_line(ed);
}

/* -------------------------------------------------------------------------- */
/* Action Registry Table                                                      */
/* -------------------------------------------------------------------------- */

typedef struct {
    const char *name;
    const char *legacy;
    action_fn   func;
} action_def_t;

static const action_def_t g_actions[] = {
    {"line-up", "CursorUp", act_cursor_up},
    {"line-down", "CursorDown", act_cursor_down},
    {"char-left", "CursorLeft", act_cursor_left},
    {"char-right", "CursorRight", act_cursor_right},
    {"select-up", "SelectUp", act_select_up},
    {"select-down", "SelectDown", act_select_down},
    {"select-char-left", "SelectLeft", act_select_left},
    {"select-char-right", "SelectRight", act_select_right},
    {"word-left", "WordLeft", act_word_left},
    {"word-right", "WordRight", act_word_right},
    {"select-word-left", "SelectWordLeft", act_select_word_left},
    {"select-word-right", "SelectWordRight", act_select_word_right},
    {"smart-home", "StartOfTextToggle", act_start_of_text_toggle},
    {"select-smart-home", "SelectToStartOfTextToggle", act_select_to_start_of_text},
    {"line-end", "EndOfLine", act_end_of_line},
    {"select-line-end", "SelectToEndOfLine", act_select_to_end_of_line},
    {"buffer-start", "CursorStart", act_cursor_start},
    {"buffer-end", "CursorEnd", act_cursor_end},
    {"select-buffer-start", "SelectToStart", act_select_to_start},
    {"select-buffer-end", "SelectToEnd", act_select_to_end},
    {"page-up", "CursorPageUp", act_cursor_page_up},
    {"page-down", "CursorPageDown", act_cursor_page_down},
    {"select-page-up", "SelectPageUp", act_select_page_up},
    {"select-page-down", "SelectPageDown", act_select_page_down},
    {"select-all", "SelectAll", act_select_all},
    {"deselect", "Deselect", act_deselect},
    {"insert-newline", "InsertNewline", act_insert_newline},
    {"insert-tab", "InsertTab", act_insert_tab},
    {"delete-char-left", "Backspace", act_backspace},
    {"delete-char-right", "Delete", act_delete},
    {"delete-word-left", "DeleteWordLeft", act_delete_word_left},
    {"copy", "Copy", act_copy},
    {NULL, "CopyLine", act_copy},
    {"cut", "Cut", act_cut},
    {NULL, "CutLine", act_cut},
    {"paste", "Paste", act_paste},
    {"delete-line", "DeleteLine", act_delete_line},
    {"move-lines-up", "MoveLinesUp", act_move_lines_up},
    {"move-lines-down", "MoveLinesDown", act_move_lines_down},
    {"duplicate-line", "Duplicate", act_duplicate_line},
    {NULL, "DuplicateLine", act_duplicate_line},
    {"undo", "Undo", act_undo},
    {"redo", "Redo", act_redo},
    {"save", "Save", act_save},
    {"save-as", "SaveAs", act_save_as},
    {"open", "OpenFile", act_open_file},
    {"quit", "Quit", act_quit},
    {"quit-all", "QuitAll", act_quit_all},
    {"execute", "CommandMode", act_command_mode},
    {"goto-line", "Goto", act_goto},
    {"find", "Find", act_find},
    {"find-literal", "FindLiteral", act_find_literal},
    {"find-next", "FindNext", act_find_next},
    {"find-prev", "FindPrevious", act_find_prev},
    {"shell-mode", "ShellMode", act_shell_mode},
    {"run-shell", "RunShell", act_run_shell},
    {"toggle-help", "ToggleHelp", act_toggle_help},
    {"guidance", "ToggleKeyMenu", act_toggle_key_menu},
    {"toggle-overwrite", "ToggleOverwriteMode", act_toggle_overwrite},

    /* Multi-cursor Actions */
    {"spawn-multi-cursor", "SpawnMultiCursor", act_spawn_cursor},
    {"skip-multi-cursor", "SkipMultiCursor", act_skip_cursor},
    {"spawn-multi-cursor-up", "SpawnMultiCursorUp", act_spawn_cursor_up},
    {"spawn-multi-cursor-down", "SpawnMultiCursorDown", act_spawn_cursor_down},
    {"spawn-multi-cursor-select", "SpawnMultiCursorSelect", act_spawn_cursor_select},
    {"remove-multi-cursor", "RemoveMultiCursor", act_remove_cursor},
    {"remove-all-multi-cursors", "RemoveAllMultiCursors", act_remove_all_cursors},

    /* Milestone 2 Actions */
    {"vsplit", "VSplit", act_vsplit},
    {"hsplit", "HSplit", act_hsplit},
    {"next-split", "NextSplit", act_next_split},
    {"prev-split", "PreviousSplit", act_prev_split},
    {"first-split", "FirstSplit", act_next_split},
    {"last-split", "LastSplit", act_prev_split},
    {"unsplit", "Unsplit", act_unsplit},
    {"new", "AddTab", act_add_tab},
    {"next-tab", "NextTab", act_next_tab},
    {"prev-tab", "PreviousTab", act_prev_tab},
    {"first-tab", "FirstTab", act_first_tab},
    {"last-tab", "LastTab", act_last_tab},
    {"toggle-softwrap", "ToggleSoftwrap", act_toggle_softwrap},
    {"toggle-ruler", "ToggleRuler", act_toggle_ruler},
    {"close", NULL, act_close},
    {"update", NULL, act_update},
    {"replace", NULL, act_replace},
    {"clear-screen", NULL, act_redraw},
    {"command-prompt", NULL, act_prompt},
    {"delete-word-right", NULL, act_delete_word_right},
    {"line-start", NULL, act_line_start},
    {"select-line-start", NULL, act_select_line_start},
    {"toggle-mark", NULL, act_toggle_mark},
    {"cancel", "cancel-mode", act_cancel},
    {"kill-line", NULL, act_kill_line},
    {NULL, NULL, NULL}
};

const char *actions_name_at(size_t index)
{
    if (index >= sizeof(g_actions) / sizeof(g_actions[0]) - 1) return NULL;
    return g_actions[index].name ? g_actions[index].name : "";
}

bool actions_execute(editor_t *ed, const char *name)
{
    if (name == NULL || *name == '\0') return false;

    if (strcmp(name, "reload-keys") == 0) return actions_reload(ed);
    if (strncmp(name, "tab-", 4) == 0 && name[4] >= '0' &&
        name[4] <= '9' && name[5] == '\0') {
        actions_select_tab(ed, name[4] == '0' ? 9 : (size_t)(name[4] - '1'));
        return true;
    }
    if (strncmp(name, "command-edit:", 13) == 0) {
        prompt_open_command_prefill(ed, name + 13);
        return true;
    }

    if (strncmp(name, "command:", 8) == 0) {
        const char *cmd = name + 8;
        if (strcmp(cmd, "togglelocal softwrap") == 0 ||
            strcmp(cmd, "toggle softwrap") == 0) {
            act_toggle_softwrap(ed);
            return true;
        }
        prompt_execute_command(ed, cmd);
        return true;
    }

    if (strcmp(name, "togglelocal softwrap") == 0 ||
        strcmp(name, "toggle softwrap") == 0) {
        act_toggle_softwrap(ed);
        return true;
    }

    /* Handle multi-action pipeline 'Action1|Action2' */
    const char *pipe = strchr(name, '|');
    if (pipe != NULL) {
        char first[64];
        size_t n = (size_t)(pipe - name);
        if (n >= sizeof(first)) n = sizeof(first) - 1;
        memcpy(first, name, n);
        first[n] = '\0';
        if (actions_execute(ed, first)) return true;
        return actions_execute(ed, pipe + 1);
    }

    if (strcmp(name, "CloseHelp") == 0) {
        return close_help_view(ed, ed->active_view);
    }

    if (strcmp(name, "RemoveAllMultiCursors") == 0) {
        if (ed->extra_count == 0) return false;
        editor_remove_all_cursors(ed);
        return true;
    }

    for (size_t i = 0; g_actions[i].func != NULL; i++) {
        if (((g_actions[i].name && strcmp(g_actions[i].name, name) == 0) ||
            (g_actions[i].legacy && strcmp(g_actions[i].legacy, name) == 0))) {
            g_actions[i].func(ed);
            return true;
        }
    }
    return false;
}

/* -------------------------------------------------------------------------- */
/* Keybinding Lookup Table                                                    */
/* -------------------------------------------------------------------------- */

typedef struct {
    tam_key_type_t type;
    uint32_t       codepoint;
    unsigned       mods;
    const char    *action;
} keybind_entry_t;

static const keybind_entry_t g_keybindings[] = {
    /* Arrow navigation */
    {TAM_KEY_UP, 0, 0, "line-up"},
    {TAM_KEY_DOWN, 0, 0, "line-down"},
    {TAM_KEY_LEFT, 0, 0, "char-left"},
    {TAM_KEY_RIGHT, 0, 0, "char-right"},
    {TAM_KEY_UP, 0, TAM_MOD_SHIFT, "select-up"},
    {TAM_KEY_DOWN, 0, TAM_MOD_SHIFT, "select-down"},
    {TAM_KEY_LEFT, 0, TAM_MOD_SHIFT, "select-char-left"},
    {TAM_KEY_RIGHT, 0, TAM_MOD_SHIFT, "select-char-right"},
    {TAM_KEY_LEFT, 0, TAM_MOD_CTRL, "word-left"},
    {TAM_KEY_RIGHT, 0, TAM_MOD_CTRL, "word-right"},
    {TAM_KEY_LEFT, 0, TAM_MOD_CTRL | TAM_MOD_SHIFT, "select-word-left"},
    {TAM_KEY_RIGHT, 0, TAM_MOD_CTRL | TAM_MOD_SHIFT, "select-word-right"},

    /* Home / End / Page */
    {TAM_KEY_HOME, 0, 0, "line-start"},
    {TAM_KEY_END, 0, 0, "line-end"},
    {TAM_KEY_HOME, 0, TAM_MOD_SHIFT, "select-line-start"},
    {TAM_KEY_END, 0, TAM_MOD_SHIFT, "select-line-end"},
    {TAM_KEY_HOME, 0, TAM_MOD_CTRL, "buffer-start"},
    {TAM_KEY_END, 0, TAM_MOD_CTRL, "buffer-end"},
    {TAM_KEY_HOME, 0, TAM_MOD_CTRL | TAM_MOD_SHIFT, "select-buffer-start"},
    {TAM_KEY_END, 0, TAM_MOD_CTRL | TAM_MOD_SHIFT, "select-buffer-end"},
    {TAM_KEY_PAGE_UP, 0, 0, "page-up"},
    {TAM_KEY_PAGE_DOWN, 0, 0, "page-down"},
    {TAM_KEY_PAGE_UP, 0, TAM_MOD_SHIFT, "select-page-up"},
    {TAM_KEY_PAGE_DOWN, 0, TAM_MOD_SHIFT, "select-page-down"},

    /* Tab navigation with Ctrl-PageUp/Down */
    {TAM_KEY_PAGE_UP, 0, TAM_MOD_CTRL, "prev-tab"},
    {TAM_KEY_PAGE_DOWN, 0, TAM_MOD_CTRL, "next-tab"},

    /* Basic edits */
    {TAM_KEY_ENTER, 0, 0, "insert-newline"},
    {TAM_KEY_TAB, 0, 0, "insert-tab"},
    {TAM_KEY_BACKSPACE, 0, 0, "delete-char-left"},
    {TAM_KEY_DELETE, 0, 0, "delete-char-right"},
    {TAM_KEY_INSERT, 0, 0, "toggle-overwrite"},
    {TAM_KEY_BACKSPACE, 0, TAM_MOD_CTRL, "delete-word-left"},
    {TAM_KEY_BACKSPACE, 0, TAM_MOD_ALT, "delete-word-left"},

    /* Common Micro Ctrl keys */
    {TAM_KEY_CHAR, 's', TAM_MOD_CTRL, "save"},
    {TAM_KEY_CHAR, 'o', TAM_MOD_CTRL, "open"},
    {TAM_KEY_CHAR, 'q', TAM_MOD_CTRL, "quit"},
    {TAM_KEY_CHAR, 'z', TAM_MOD_CTRL, "undo"},
    {TAM_KEY_CHAR, 'y', TAM_MOD_CTRL, "redo"},
    {TAM_KEY_CHAR, 'c', TAM_MOD_CTRL, "copy"},
    {TAM_KEY_CHAR, 'x', TAM_MOD_CTRL, "cut"},
    {TAM_KEY_CHAR, 'v', TAM_MOD_CTRL, "paste"},
    {TAM_KEY_CHAR, 'a', TAM_MOD_CTRL, "select-all"},
    {TAM_KEY_CHAR, 'd', TAM_MOD_CTRL, "close"},
    {TAM_KEY_CHAR, 'e', TAM_MOD_CTRL, "execute"},
    {TAM_KEY_CHAR, 'l', TAM_MOD_CTRL, "clear-screen"},
    {TAM_KEY_CHAR, 'f', TAM_MOD_CTRL, "find"},
    {TAM_KEY_CHAR, 'n', TAM_MOD_CTRL, "new"},
    {TAM_KEY_CHAR, 'k', TAM_MOD_CTRL, "kill-line"},
    {TAM_KEY_CHAR, 'r', TAM_MOD_CTRL, "replace"},

    {TAM_KEY_CHAR, 'u', TAM_MOD_CTRL, "update"},
    {TAM_KEY_CHAR, 'g', TAM_MOD_CTRL, "guidance"},
    {TAM_KEY_CHAR, '<', TAM_MOD_ALT, "buffer-start"},
    {TAM_KEY_CHAR, '>', TAM_MOD_ALT, "buffer-end"},
    {TAM_KEY_CHAR, 'd', TAM_MOD_ALT, "delete-word-right"},
    {TAM_KEY_CHAR, 'e', TAM_MOD_ALT, "command-prompt"},
    {TAM_KEY_CHAR, 'j', TAM_MOD_ALT, "find-next"},
    {TAM_KEY_CHAR, 'J', TAM_MOD_ALT, "find-prev"},
    {TAM_KEY_CHAR, 't', TAM_MOD_ALT, "next-tab"},
    {TAM_KEY_CHAR, 'T', TAM_MOD_ALT, "prev-tab"},
    {TAM_KEY_CHAR, 'n', TAM_MOD_ALT, "next-tab"},
    {TAM_KEY_CHAR, 'p', TAM_MOD_ALT, "prev-tab"},
    {TAM_KEY_CHAR, '1', TAM_MOD_ALT, "tab-1"},
    {TAM_KEY_CHAR, '2', TAM_MOD_ALT, "tab-2"},
    {TAM_KEY_CHAR, '3', TAM_MOD_ALT, "tab-3"},
    {TAM_KEY_CHAR, '4', TAM_MOD_ALT, "tab-4"},
    {TAM_KEY_CHAR, '5', TAM_MOD_ALT, "tab-5"},
    {TAM_KEY_CHAR, '6', TAM_MOD_ALT, "tab-6"},
    {TAM_KEY_CHAR, '7', TAM_MOD_ALT, "tab-7"},
    {TAM_KEY_CHAR, '8', TAM_MOD_ALT, "tab-8"},
    {TAM_KEY_CHAR, '9', TAM_MOD_ALT, "tab-9"},
    {TAM_KEY_CHAR, '0', TAM_MOD_ALT, "tab-0"},
    {TAM_KEY_CHAR, 'i', TAM_MOD_ALT, "next-split"},
    {TAM_KEY_CHAR, 'I', TAM_MOD_ALT, "prev-split"},
    {TAM_KEY_DELETE, 0, TAM_MOD_CTRL, "delete-word-right"},
    {TAM_KEY_ENTER, 0, TAM_MOD_ALT, "insert-newline"},

    /* Secondary editor bindings */
    {TAM_KEY_CHAR, 'f', TAM_MOD_ALT, "find-literal"},
    {TAM_KEY_CHAR, 'w', TAM_MOD_ALT, "toggle-softwrap"},
    {TAM_KEY_CHAR, 'm', TAM_MOD_ALT, "toggle-mark"},
    {TAM_KEY_CHAR, '.', TAM_MOD_ALT, "word-right"},
    {TAM_KEY_CHAR, ',', TAM_MOD_ALT, "word-left"},
    {TAM_KEY_CHAR, 'N', TAM_MOD_ALT, "spawn-multi-cursor"},
    {TAM_KEY_CHAR, 'M', TAM_MOD_ALT, "spawn-multi-cursor-select"},
    {TAM_KEY_CHAR, 'x', TAM_MOD_ALT, "skip-multi-cursor"},
    {TAM_KEY_CHAR, 'P', TAM_MOD_ALT, "remove-multi-cursor"},
    {TAM_KEY_CHAR, 'c', TAM_MOD_ALT, "remove-all-multi-cursors"},
    {TAM_KEY_UP, 0, TAM_MOD_ALT | TAM_MOD_SHIFT, "spawn-multi-cursor-up"},
    {TAM_KEY_DOWN, 0, TAM_MOD_ALT | TAM_MOD_SHIFT, "spawn-multi-cursor-down"},
    {TAM_KEY_UP, 0, TAM_MOD_ALT, "move-lines-up"},
    {TAM_KEY_DOWN, 0, TAM_MOD_ALT, "move-lines-down"},

    /* Function keys */
    {TAM_KEY_F1, 0, 0, "guidance"},
    {TAM_KEY_F2, 0, 0, "save"},
    {TAM_KEY_F3, 0, 0, "find-next"},
    {TAM_KEY_F4, 0, 0, "quit"},
    {TAM_KEY_F7, 0, 0, "find"},
    {TAM_KEY_F10, 0, 0, "quit"},

    /* Esc */
    {TAM_KEY_ESC, 0, 0, "cancel"},

    {TAM_KEY_NONE, 0, 0, NULL}
};

static const char *active_key(const editor_t *ed, const tam_key_event_t *event);

const char *actions_lookup_key_description(const editor_t *ed, const tam_key_event_t *ev)
{
    if (!ed || !ev) return NULL;
    if (ed->bindings != NULL) return active_key(ed, ev);
    for (custom_keybind_t *ckb = ed->keybindings; ckb != NULL; ckb = ckb->next) {
        if (ckb->type == ev->type && ckb->mods == ev->mods) {
            if (ckb->type == TAM_KEY_CHAR && ckb->codepoint != 0) {
                if (ckb->codepoint != ev->codepoint) {
                    continue;
                }
            }
            return ckb->action;
        }
    }
    for (size_t i = 0; g_keybindings[i].action != NULL; i++) {
        const keybind_entry_t *kb = &g_keybindings[i];
        if (kb->type == ev->type && kb->mods == ev->mods) {
            if (kb->type == TAM_KEY_CHAR && kb->codepoint != 0) {
                if (kb->codepoint != ev->codepoint) {
                    continue;
                }
            }
            return kb->action;
        }
    }
    return NULL;
}

void actions_open_keybindings_help(editor_t *ed)
{
    if (!ed) return;
    if (ed->window != NULL) {
        ed->window->guide(ed->window->ctx);
        return;
    }
    if (ed->ui != NULL) {
        (void)tam_tui_help(ed->ui);
        return;
    }
    if (is_help_view(ed->active_view) && strcmp(ed->path, "help:keybindings") == 0 &&
        close_help_view(ed, ed->active_view)) return;
    tam_str_t out = tam_str_new("# tam-edit Keybindings\n\n");
    if (!out) return;

    if (ed->keybindings != NULL) {
        out = tam_str_cat(out, "## Custom Bindings (settings.ini)\n\n");
        for (custom_keybind_t *ckb = ed->keybindings; ckb != NULL; ckb = ckb->next) {
            char kbuf[64];
            keybind_format_string(ckb->type, ckb->codepoint, ckb->mods, kbuf, sizeof(kbuf));
            char line[256];
            snprintf(line, sizeof(line), "  %-20s -> %s\n", kbuf, ckb->action ? ckb->action : "");
            out = tam_str_cat(out, line);
        }
        out = tam_str_cat(out, "\n");
    }

    out = tam_str_cat(out, "## Default Keybindings\n\n");
    for (size_t i = 0; g_keybindings[i].action != NULL; i++) {
        tam_key_event_t key = {.type = g_keybindings[i].type,
                               .codepoint = g_keybindings[i].codepoint,
                               .mods = g_keybindings[i].mods};
        if (actions_lookup_key_description(ed, &key) != g_keybindings[i].action) continue;
        char kbuf[64];
        keybind_format_string(g_keybindings[i].type, g_keybindings[i].codepoint,
                              g_keybindings[i].mods, kbuf, sizeof(kbuf));
        char line[256];
        snprintf(line, sizeof(line), "  %-20s -> %s\n", kbuf, g_keybindings[i].action);
        out = tam_str_cat(out, line);
    }

    out = tam_str_cat(out,
        "\n## Mouse Bindings\n\n"
        "  LeftClick            -> Move cursor\n"
        "  LeftDrag             -> Select text\n"
        "  RightClick           -> Paste\n"
        "  WheelUp / WheelDown  -> Scroll view\n"
        "  Ctrl+LeftClick       -> Toggle multi-cursor\n");

    editor_open_scratch(ed, "help:keybindings", out, true);
    tam_str_free(out);
}

static const action_def_t *find_action(const char *name, size_t len)
{
    for (size_t i = 0; g_actions[i].func != NULL; i++) {
        const char *a = g_actions[i].name, *b = g_actions[i].legacy;
        if ((a && strlen(a) == len && memcmp(a, name, len) == 0) ||
            (b && strlen(b) == len && memcmp(b, name, len) == 0))
            return &g_actions[i];
    }
    return NULL;
}

/* Whether actions_execute always handles this name, so that a key bound
 * to it no longer reaches its default. */
static bool action_takes_key(const char *name)
{
    if (strncmp(name, "command:", 8) == 0 || strncmp(name, "command-edit:", 13) == 0 ||
        strcmp(name, "togglelocal softwrap") == 0 || strcmp(name, "toggle softwrap") == 0)
        return true;
    const char *pipe = strchr(name, '|');
    if (pipe != NULL) {
        char first[64];
        snprintf(first, sizeof(first), "%.*s", (int)(pipe - name), name);
        return action_takes_key(first) || action_takes_key(pipe + 1);
    }
    /* These two decline when there is nothing to close or remove. */
    if (strcmp(name, "CloseHelp") == 0 || strcmp(name, "RemoveAllMultiCursors") == 0)
        return false;
    return find_action(name, strlen(name)) != NULL;
}

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

typedef struct {
    char id[32];
    char title[128];
    char *payload;
} legacy_action_t;

typedef struct {
    char title[64];
    char keys[TAM_TUI_KEYS_MAX][64];
} action_text_t;

struct edit_bindings {
    tam_tui_actions_t *shared;
    action_text_t text[COUNT(g_actions) + 11];
    size_t count;
    legacy_action_t *legacy;
    size_t nlegacy;
};

tam_tui_actions_t *actions_table(const editor_t *ed)
{
    return ed->bindings != NULL ? ed->bindings->shared : NULL;
}

static const char *active_key(const editor_t *ed, const tam_key_event_t *event)
{
    return tam_tui_actions_lookup(ed->bindings->shared, EDIT_CONTEXT, event);
}

static void free_bindings(struct edit_bindings *b)
{
    if (b == NULL) return;
    tam_tui_actions_free(b->shared);
    for (size_t i = 0; i < b->nlegacy; i++) free(b->legacy[i].payload);
    free(b->legacy);
    free(b);
}

static int add_action(struct edit_bindings *b, const char *id,
                      const char *title, unsigned flags)
{
    action_text_t *storage = &b->text[b->count++];
    snprintf(storage->title, sizeof(storage->title), "%s", title ? title : id);
    if (title == NULL) {
        for (char *p = storage->title; *p; p++)
            if (*p == '-') *p = ' ';
        storage->title[0] = (char)toupper((unsigned char)storage->title[0]);
    }
    tam_tui_action_t a = {.id = id, .title = storage->title, .flags = flags};
    size_t n = 0;
    for (size_t i = 0; g_keybindings[i].action != NULL; i++) {
        const keybind_entry_t *k = &g_keybindings[i];
        if (strcmp(k->action, id) != 0) continue;
        if (n == TAM_TUI_KEYS_MAX) return -1;
        keybind_format_string(k->type, k->codepoint, k->mods,
                              storage->keys[n], sizeof(storage->keys[n]));
        a.keys[n] = storage->keys[n];
        n++;
    }
    return tam_tui_actions_add(b->shared, EDIT_CONTEXT, &a, 1);
}

static bool same_binding(const custom_keybind_t *a, const custom_keybind_t *b)
{
    return a->type == b->type && a->mods == b->mods && a->codepoint == b->codepoint;
}

static const char *legacy_id(struct edit_bindings *b, const custom_keybind_t *key)
{
    const action_def_t *def = find_action(key->action, strlen(key->action));
    bool conditional = strcmp(key->action, "CloseHelp") == 0 ||
                       strcmp(key->action, "RemoveAllMultiCursors") == 0;
    if (def != NULL && !conditional) {
        for (size_t i = 0; g_actions[i].func != NULL; i++)
            if (g_actions[i].func == def->func && g_actions[i].name != NULL)
                return def->name != NULL ? def->name : g_actions[i].name;
    }
    if (!conditional && !action_takes_key(key->action)) return "";

    legacy_action_t *a = &b->legacy[b->nlegacy++];
    snprintf(a->id, sizeof(a->id), "legacy-%x-%x-%x", (unsigned)key->type,
             (unsigned)key->codepoint, key->mods);
    a->payload = strdup(key->action);
    if (a->payload == NULL) return NULL;
    snprintf(a->title, sizeof(a->title), "%s", a->payload);
    for (char *p = a->title; *p != '\0'; p++)
        if ((unsigned char)*p < 0x20 || *p == 0x7f) *p = ' ';
    tam_tui_action_t action = {.id = a->id, .title = a->title};
    return tam_tui_actions_add(b->shared, EDIT_CONTEXT, &action, 1) == 0 ? a->id : NULL;
}

static int add_compatibility(struct edit_bindings *b, const custom_keybind_t *custom)
{
    size_t count = 0;
    for (const custom_keybind_t *k = custom; k != NULL; k = k->next) count++;
    if (count == 0) return tam_tui_actions_key_layer(b->shared, true, NULL, NULL);
    b->legacy = calloc(count, sizeof(*b->legacy));
    if (b->legacy == NULL) return -1;
    tam_str_t lines = tam_str_new("");
    if (lines == NULL) return -1;
    for (const custom_keybind_t *k = custom; k != NULL; k = k->next) {
        const custom_keybind_t *earlier = custom;
        while (earlier != k && (!same_binding(k, earlier) || earlier->action == NULL ||
               (!action_takes_key(earlier->action) &&
                strcmp(earlier->action, "CloseHelp") != 0 &&
                strcmp(earlier->action, "RemoveAllMultiCursors") != 0)))
            earlier = earlier->next;
        if (earlier != k || k->action == NULL) continue;
        const char *id = legacy_id(b, k);
        if (id == NULL) {
            tam_str_free(lines);
            return -1;
        }
        if (*id == '\0') continue;
        char key[64];
        keybind_format_string(k->type, k->codepoint, k->mods, key, sizeof(key));
        char *scalar = strstr(key, "U+");
        if (scalar != NULL) memmove(scalar + 1, scalar + 2, strlen(scalar + 2) + 1);
        tam_str_t next = tam_str_cat_printf(lines, "bind tam-edit." EDIT_CONTEXT " %s %s\n", key, id);
        if (next == NULL) {
            tam_str_free(lines);
            return -1;
        }
        lines = next;
    }
    int rc = tam_tui_actions_key_layer(b->shared, true, lines, "settings.ini [bindings]");
    tam_str_free(lines);
    return rc;
}

static struct edit_bindings *build_bindings(const custom_keybind_t *custom,
                                            char *err, size_t cap, bool strict)
{
    static const struct { const char *id, *title; } hints[] = {
        {"guidance", "Guide"}, {"quit", "Quit"}, {"execute", "Commands"},
        {"save", "Save"}, {"find", "Find"},
    };
    static const char *const tabs[] = {
        "tab-1", "tab-2", "tab-3", "tab-4", "tab-5",
        "tab-6", "tab-7", "tab-8", "tab-9", "tab-0",
    };
    struct edit_bindings *b = calloc(1, sizeof(*b));
    if (b == NULL) return NULL;
    b->shared = tam_tui_actions_new("tam-edit");
    if (b->shared == NULL) goto fail;
    for (size_t i = 0; i < COUNT(hints); i++)
        if (add_action(b, hints[i].id, hints[i].title, TAM_TUI_HINT) < 0) goto fail;
    for (size_t i = 0; g_actions[i].func != NULL; i++) {
        const char *id = g_actions[i].name;
        if (id == NULL) continue;
        size_t j = 0;
        while (j < COUNT(hints) && strcmp(hints[j].id, id) != 0) j++;
        if (j == COUNT(hints) && add_action(b, id, NULL, 0) < 0) goto fail;
    }
    for (size_t i = 0; i < COUNT(tabs); i++) {
        char title[32];
        snprintf(title, sizeof(title), "Tab %zu", i + 1);
        if (add_action(b, tabs[i], title, 0) < 0) goto fail;
    }
    static const tam_tui_action_t window[] = {
        {"zoom-in", "Larger text", {"Ctrl+=", "Ctrl++"}, 0},
        {"zoom-out", "Smaller text", {"Ctrl+-"}, 0},
        {"zoom-reset", "Normal text size", {"Ctrl+0"}, 0},
    };
    if (add_action(b, "reload-keys", "Reload keys", 0) < 0 ||
        tam_tui_actions_add(b->shared, EDIT_WINDOW_CONTEXT, window, COUNT(window)) < 0 ||
        add_compatibility(b, custom) < 0) goto fail;

    const char *prefix = getenv("TAM_EDIT_PREFIX");
    if (tam_tui_actions_load(b->shared, true, prefix, err, cap) < 0) {
        char key[64];
        if (strict || !tam_tui_actions_key(b->shared, EDIT_CONTEXT, "quit",
                                           key, sizeof(key))) goto fail;
    }
    return b;
fail:
    free_bindings(b);
    return NULL;
}

static void activate_bindings(editor_t *ed, struct edit_bindings *next)
{
    tam_tui_use(ed->ui, next->shared, EDIT_CONTEXT);
    free_bindings(ed->bindings);
    ed->bindings = next;
}

bool actions_ui_init(editor_t *ed)
{
    char err[256] = "";
    struct edit_bindings *next = build_bindings(ed->keybindings, err, sizeof(err), false);
    if (err[0] != '\0') editor_set_message(ed, "%s", err);
    if (next == NULL) return false;
    activate_bindings(ed, next);
    return true;
}

void actions_ui_free(editor_t *ed)
{
    free_bindings(ed->bindings);
    ed->bindings = NULL;
}

bool actions_reload(editor_t *ed)
{
    if (ed->bindings == NULL) return false;
    char err[256] = "";
    config_t config;
    config_init_defaults(&config);
    custom_keybind_t *custom = NULL;
    config_load(&config, &custom);
    struct edit_bindings *next = build_bindings(custom, err, sizeof(err), true);
    if (next == NULL) {
        keybinds_free(custom);
        editor_set_message(ed, "%s", err[0] != '\0' ? err : "Cannot reload keys");
        return true;
    }
    /* Avoid an overlay retaining an action string owned by the old table. */
    if (!ed->prompt.active) tam_tui_dismiss(ed->ui);
    keybinds_free(ed->keybindings);
    ed->keybindings = custom;
    activate_bindings(ed, next);
    editor_set_message(ed, "Reloaded keys");
    return true;
}

bool actions_reload_files(editor_t *ed)
{
    char err[256] = "";
    int rc = tam_tui_actions_reload(ed->bindings->shared, err, sizeof(err));
    editor_set_message(ed, "%s", rc == 0 ? "Reloaded keys" :
                       err[0] != '\0' ? err : "Cannot reload keys");
    return true;
}

int actions_keys_watch(editor_t *ed)
{
    return tam_tui_keys_watch(ed->bindings->shared);
}

bool actions_keys_signaled(editor_t *ed, int fd)
{
    return tam_tui_keys_signaled(ed->bindings->shared, fd);
}

static int write_binds(void *ctx, const char *bytes, size_t len)
{
    return fwrite(bytes, 1, len, ctx) == len ? 0 : -1;
}

int actions_print_binds(const custom_keybind_t *custom, FILE *out)
{
    char err[256] = "";
    struct edit_bindings *b = build_bindings(custom, err, sizeof(err), false);
    if (err[0] != '\0') fprintf(stderr, "tam-edit: %s\n", err);
    if (b == NULL) return -1;
    int rc = tam_tui_actions_binds(b->shared, write_binds, out);
    free_bindings(b);
    return rc;
}

static bool insert_key(editor_t *ed, const tam_key_event_t *key)
{
    if (key->type != TAM_KEY_CHAR || (key->mods & ~TAM_MOD_SHIFT) != 0 ||
        key->codepoint < 0x20 || key->codepoint == 0x7f) return false;
    ed->mark = false;
    editor_insert_codepoint(ed, key->codepoint);
    return true;
}

bool actions_handle_event(editor_t *ed, const tam_tui_event_t *event)
{
    if (event->type == TAM_TUI_EVENT_TEXT) return insert_key(ed, &event->key);
    if (event->type != TAM_TUI_EVENT_ACTION) return false;
    if (actions_execute(ed, event->action)) return true;
    for (size_t i = 0; i < ed->bindings->nlegacy; i++) {
        const legacy_action_t *a = &ed->bindings->legacy[i];
        if (strcmp(a->id, event->action) == 0) {
            if (actions_execute(ed, a->payload)) return true;
            return actions_handle_key(ed, &event->key, page_height(ed));
        }
    }
    return false;
}

bool actions_handle_key(editor_t *ed, const tam_key_event_t *ev, int text_rows)
{
    (void)text_rows;

    /* 1. Look up in custom user keybindings first */
    for (custom_keybind_t *ckb = ed->keybindings; ckb != NULL; ckb = ckb->next) {
        if (ckb->type == ev->type && ckb->mods == ev->mods) {
            if (ckb->type == TAM_KEY_CHAR && ckb->codepoint != 0) {
                if (ckb->codepoint != ev->codepoint) {
                    continue;
                }
            }
            if (actions_execute(ed, ckb->action)) {
                return true;
            }
        }
    }

    /* 2. Look up in default keybindings table */
    for (size_t i = 0; g_keybindings[i].action != NULL; i++) {
        const keybind_entry_t *kb = &g_keybindings[i];
        if (kb->type == ev->type && kb->mods == ev->mods) {
            if (kb->type == TAM_KEY_CHAR && kb->codepoint != 0) {
                if (kb->codepoint != ev->codepoint) {
                    continue;
                }
            }
            if (actions_execute(ed, kb->action)) {
                return true;
            }
        }
    }

    /* 3. Regular character insertion */
    if (ev->type == TAM_KEY_CHAR &&
        (ev->mods == 0 || ev->mods == TAM_MOD_SHIFT) &&
        ev->codepoint >= 0x20 && ev->codepoint != 0x7F) {
        ed->mark = false;
        editor_insert_codepoint(ed, ev->codepoint);
        return true;
    }

    return false;
}
